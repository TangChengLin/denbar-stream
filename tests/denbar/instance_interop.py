"""@file Loopback-only mTLS v1 smoke test with ephemeral identities and a synthetic gateway."""

import base64
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import socket
import sqlite3
import ssl
import struct
import subprocess
import sys
import tempfile
import time
from zipfile import ZipFile


def require(condition, stage):
    """Fail without reflecting credentials or frame contents."""
    if not condition:
        raise RuntimeError(stage)


def credentials(root):
    """Generate temporary host and gateway leaf identities under the ignored test build."""
    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=root, check=True, capture_output=True)

    openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=local-test",
            "-keyout", "ca.key", "-out", "gateway-ca.pem", "-addext", "basicConstraints=critical,CA:TRUE")
    for leaf in ["gateway", "host", "wrong-name"]:
        openssl("req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=" + leaf,
                "-keyout", leaf + "-key.pem", "-out", leaf + ".csr")
        usage = {"host": "clientAuth", "gateway": "serverAuth\nsubjectAltName=IP:127.0.0.1,DNS:localhost",
                 "wrong-name": "serverAuth\nsubjectAltName=DNS:other.invalid"}[leaf]
        (root / "extensions").write_text("extendedKeyUsage=" + usage + "\n", encoding="ascii")
        openssl("x509", "-req", "-days", "1", "-in", leaf + ".csr", "-CA", "gateway-ca.pem",
                "-CAkey", "ca.key", "-CAcreateserial", "-extfile", "extensions", "-out", leaf + ".pem")
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(root / "gateway.pem", root / "gateway-key.pem")
    context.load_verify_locations(root / "gateway-ca.pem")
    context.verify_mode = ssl.CERT_REQUIRED
    return context


def verify_server_name(root, binary, listener):
    """A CA-signed certificate for a different host must not receive an upgrade or identity inventory."""
    mismatch = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    mismatch.load_cert_chain(root / "wrong-name.pem", root / "wrong-name-key.pem")
    process = subprocess.Popen([binary], cwd=root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        raw, _ = listener.accept()
        raw.settimeout(5)
        try:
            with mismatch.wrap_socket(raw, server_side=True):
                raise RuntimeError("invalid server name accepted")
        except ssl.SSLError as error:
            require("ALERT" in str(error.reason), "missing TLS rejection")
    finally:
        process.terminate()
        process.wait(timeout=10)


def upgrade(client):
    """Require the exact instance channel and a TLS-authenticated client."""
    headers = b""
    while not headers.endswith(b"\r\n\r\n"):
        chunk = client.recv(1)
        require(chunk and len(headers) < 8192, "incomplete upgrade")
        headers += chunk
    require(headers.startswith(b"GET /ws/instance HTTP/1.1\r\n") and client.getpeercert(), "wrong endpoint")
    require(b"authorization:" not in headers.lower() and b"sec-websocket-protocol:" not in headers.lower(), "mixed channel")
    nonce = re.search(rb"Sec-WebSocket-Key:\s*(\S+)", headers, re.I)[1]
    digest = hashlib.sha1(nonce + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()
    client.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   b"Sec-WebSocket-Accept: " + base64.b64encode(digest) + b"\r\n\r\n")


def receive(client):
    """Decode one small masked text message from the compiled instance client."""
    def exact(count):
        data = b""
        while len(data) < count:
            chunk = client.recv(count - len(data))
            require(chunk, "unexpected connection close")
            data += chunk
        return data

    flags, length = exact(2)
    require(flags == 0x81 and 128 <= length < 255, "invalid client frame")
    size = length & 127
    if size == 126:
        size = int.from_bytes(exact(2), "big")
    mask = exact(4)
    return json.loads(bytes(byte ^ mask[i % 4] for i, byte in enumerate(exact(size))))


def send(client, frame):
    """Send a short, single text frame."""
    data = json.dumps(frame, separators=(",", ":")).encode()
    header = bytes((129, len(data))) if len(data) < 126 else struct.pack(">BBH", 129, 126, len(data))
    client.sendall(header + data)


def new_id():
    """Use a fresh, schema-valid outer ULID for each simulated delivery."""
    return "01J" + secrets.token_hex(12).upper()[:23]


def reply(client, request, frames):
    """Correlate only the actual hello or ping on this connection."""
    response = {"v": 1, "id": new_id(), "type": request["type"] + ".result",
                "ts": int(time.time() * 1000), "payload": {}, "re": request["id"], "code": 0, "msg": ""}
    send(client, response)
    frames.append(response)


def check_schema(archive, frames):
    """Validate the captured wire and published examples using the checkout's AJV 2020 validator."""
    with ZipFile(archive) as bundle:
        schemas = {Path(name).name.removesuffix(".schema.json"): json.loads(bundle.read(name))
                   for name in bundle.namelist() if name.startswith("docs/protocol/schema/instance/")}
        examples = [json.loads(bundle.read(name)) for name in bundle.namelist()
                    if name.startswith("docs/protocol/examples/instance/")]
    validate_frames(schemas, frames + examples)
    print(f"Schema OK: {len(schemas)} published instance schemas, {len(examples)} examples, {len(frames)} wire frames")


def validate_frames(schemas, frames):
    """Keep all example values and captured wire data inside the validator's input pipe."""
    script = """
const Ajv = require('ajv/dist/2020');
const ajv = new Ajv({strict:false});
const {schemas, frames} = JSON.parse(require('fs').readFileSync(0, 'utf8'));
for (const frame of frames) {
  if (!ajv.validate(schemas[frame.type], frame)) process.exit(1);
}
"""
    subprocess.run([os.environ["DENBAR_NATIVE_NODE"], "-e", script], check=True,
                   input=json.dumps({"schemas": schemas, "frames": frames}).encode(), capture_output=True)


def stop_peer(root, process):
    """Request the same stop token used by SCM while a loopback read is outstanding."""
    marker = root / "stop-peer"
    marker.touch()
    try:
        require(process.wait(timeout=5) == 0, "unclean peer exit")
    finally:
        marker.unlink(missing_ok=True)


def exercise(root, binary, listener, context, frames, command, restart):
    """Check correlation, redelivery, registration recovery, and independent heartbeat timers."""
    if not restart:
        (root / "slow-command").touch()
    process = subprocess.Popen([binary], cwd=root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        raw, _ = listener.accept()
        raw.settimeout(7)
        with context.wrap_socket(raw, server_side=True) as client:
            upgrade(client)
            hello = receive(client)
            frames.append(hello)
            require(hello["type"] == "hello", "first frame")
            previous = hello["payload"].get("lastCompletedCommandId")
            require(previous == (command["payload"]["commandId"] if restart else None), "completion recovery")

            reply(client, hello, frames)
            results = []
            receipts = []
            pings = []
            health = []
            start = time.monotonic()
            sent = None
            while time.monotonic() - start < 30:
                frame = receive(client)
                frames.append(frame)
                kind = frame["type"]
                elapsed = time.monotonic() - start
                if kind == "ping":
                    reply(client, frame, frames)
                    pings.append(elapsed)
                elif kind == "health":
                    health.append(elapsed)
                    if len(health) == 2:
                        (root / "pause-health").touch()
                elif kind == "event":
                    require(frame["payload"]["kind"] == "SELF_CHECK_FAILED", "synthetic readiness")
                elif kind == "cmd.ack":
                    require(sent is not None and elapsed - sent < 5 and len(receipts) < 2, "late or unexpected receipt")
                    require(frame["payload"]["commandId"] == command["payload"]["commandId"], "ack correlation")
                    receipts.append(elapsed - sent)
                elif kind == "cmd.result":
                    require(sent is not None and len(receipts) > len(results) and frame["payload"]["success"] is False
                            and frame["payload"]["reason"] == "capability_unavailable", "unsafe acceptance")
                    if not restart and not results:
                        require(elapsed - sent >= 2.4 and len(receipts) == 2 and
                                sum(ping > sent for ping in pings) >= 2, "command blocked receipt or ping")
                        (root / "slow-command").unlink()
                    results.append(frame["payload"])
                else:
                    raise RuntimeError("unpublished message")
                if health and sent is None:
                    sent = elapsed
                    for _ in range(2):
                        request = dict(command, id=new_id())
                        send(client, request)
                        frames.append(request)
                if len(results) == 2 and (restart or (len(health) >= 2 and elapsed - health[1] > 16)):
                    break
            require(len(results) == len(receipts) == 2 and results[0] == results[1], "result replay")
            print(f"Receipt maximum {max(receipts) * 1000:.0f} ms, restart={restart}")
            if not restart:
                require(len(health) == 2 and 4.5 < health[1] - health[0] < 6.5, "health cadence")
                require(len(pings) >= 20 and all(0.7 < b - a < 1.6 for a, b in zip(pings, pings[1:])), "ping cadence")
                require(pings[-1] - health[-1] > 15, "independent ping")
                (root / "pause-health").unlink()
                print(f"Heartbeat OK: {len(pings)} pings, 2 health reports, >15s telemetry silence")
            # Keep the first restart abrupt, then also check an orderly service stop with an open socket.
            if restart:
                stop_peer(root, process)
    finally:
        if process.poll() is None:
            process.terminate()
        process.wait(timeout=10)


def published_commands(archive):
    """Read exactly the six published instance request fixtures without extracting their contents."""
    with ZipFile(archive) as bundle:
        commands = []
        for action in ("prepare", "recycle", "content", "maintain", "reboot", "restore"):
            kind = "cmd." + action
            command = json.loads(bundle.read("docs/protocol/examples/instance/" + kind + ".json"))
            require(command["type"] == kind, "unexpected published command type")
            commands.append(command)
        return commands


def reconnect(root, binary, listener, context, frames, prepare, examples):
    """Exercise real reconnect after a command before hello and after an unobserved result."""
    previous = prepare["payload"]["commandId"]
    recycle = {"commandId": new_id(), "sessionId": prepare["payload"]["sessionId"]}
    restore = {"commandId": new_id()}
    process = subprocess.Popen([binary], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for attempt in range(3):
            raw, _ = listener.accept()
            raw.settimeout(7)
            with context.wrap_socket(raw, server_side=True) as client:
                upgrade(client)
                hello = receive(client)
                frames.append(hello)
                require(hello["type"] == "hello" and hello["payload"]["lastCompletedCommandId"] == previous,
                        "incorrect recovery after transport loss")

                def deliver(kind, payload):
                    frame = {"v": 1, "id": new_id(), "ts": int(time.time() * 1000),
                             "type": kind, "payload": payload}
                    send(client, frame)
                    frames.append(frame)

                def expect(kind, command_id, reason=None):
                    deadline = time.monotonic() + 5
                    while time.monotonic() < deadline:
                        frame = receive(client)
                        frames.append(frame)
                        if frame["type"] == "ping":
                            reply(client, frame, frames)
                        elif frame["type"] not in ("health", "event"):
                            expected = {"commandId": command_id}
                            if reason is not None:
                                expected.update(success=False, reason=reason)
                            require(frame["type"] == kind and frame["payload"] == expected,
                                    "unexpected receipt, result or side effect")
                            return
                    raise RuntimeError("command timeout")

                if attempt == 0:
                    deliver("cmd.recycle", recycle)
                    try:
                        require(not client.recv(1), "command accepted before registration")
                    except (ConnectionResetError, ssl.SSLEOFError):
                        pass
                    continue
                reply(client, hello, frames)
                deliver("cmd.recycle", recycle)
                expect("cmd.ack", recycle["commandId"])
                if attempt == 1:
                    # Drop the connection before reading the result. The next hello must carry this command.
                    previous = recycle["commandId"]
                    continue
                expect("cmd.result", previous, "capability_unavailable")
                deliver("cmd.recycle", dict(recycle, sessionId=new_id()))
                expect("cmd.result", previous, "command_conflict")
                deliver("cmd.restore", restore)
                expect("cmd.ack", restore["commandId"])
                expect("cmd.result", restore["commandId"], "unsupported_command")
                for command in examples:
                    reason = ("capability_unavailable" if command["type"] in ("cmd.prepare", "cmd.recycle")
                              else "unsupported_command")
                    command_id = command["payload"]["commandId"]
                    for request in (command, dict(command, id=new_id())):
                        send(client, request)
                        frames.append(request)
                        expect("cmd.ack", command_id)
                        expect("cmd.result", command_id, reason)
                stop_peer(root, process)
    finally:
        if process.poll() is None:
            process.terminate()
        out, error = process.communicate(timeout=10)
    require(not out and not error, "unexpected gateway logging")
    with sqlite3.connect((root / "commands.db").as_uri() + "?mode=ro", uri=True) as journal:
        rows = journal.execute("SELECT kind,completed FROM commands ORDER BY completed").fetchall()
        expected = [("cmd.prepare", 1), ("cmd.recycle", 2), ("cmd.restore", 3)]
        expected.extend((command["type"], i) for i, command in enumerate(examples, 4))
        require(rows == expected, "duplicate ledger effect")
        require(journal.execute("SELECT state FROM host").fetchone() == ("null",), "unexpected lease")
    journal.close()
    print("Reconnect OK: two reconnects, early command rejected, result recovered, conflict and restore denied")
    if examples:
        print(f"Published replay OK: {len(examples)} commands, two receipts each, one completion each, no lease")


def saturated_redelivery(root, binary, listener, context, frames, prepare):
    """Bound a redelivery burst while the first execution is slow and recover its only result."""
    (root / "slow-command").touch()
    payload = dict(prepare["payload"], commandId=new_id(), sessionId=new_id())
    process = subprocess.Popen([binary], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for attempt in range(2):
            raw, _ = listener.accept()
            raw.settimeout(7)
            with context.wrap_socket(raw, server_side=True) as client:
                upgrade(client)
                hello = receive(client)
                frames.append(hello)
                require(hello["type"] == "hello", "missing burst registration")
                if attempt:
                    require(hello["payload"]["lastCompletedCommandId"] == payload["commandId"], "lost queued execution")
                    (root / "slow-command").unlink()
                reply(client, hello, frames)
                for _ in range(1 if attempt else 18):
                    request = dict(prepare, id=new_id(), ts=int(time.time() * 1000), payload=payload)
                    send(client, request)
                    frames.append(request)
                acks = 0
                started = time.monotonic()
                while True:
                    frame = receive(client)
                    frames.append(frame)
                    if frame["type"] == "ping":
                        reply(client, frame, frames)
                    elif frame["type"] == "cmd.ack":
                        acks += 1
                        require(frame["payload"] == {"commandId": payload["commandId"]} and
                                time.monotonic() - started < 5, "burst receipt mismatch")
                        if not attempt and acks == 17:
                            # One active execution plus sixteen queued replays. No receipt for excess work.
                            try:
                                require(not client.recv(1), "unbounded redelivery queue")
                            except (ConnectionResetError, ssl.SSLEOFError):
                                pass
                            break
                    elif frame["type"] == "cmd.result":
                        require(attempt and acks == 1 and frame["payload"] ==
                                {"commandId": payload["commandId"], "success": False,
                                 "reason": "capability_unavailable"}, "invalid burst result")
                        break
                    else:
                        require(frame["type"] in ("event", "health"), "unexpected burst message")
                if attempt:
                    stop_peer(root, process)
    finally:
        if process.poll() is None:
            process.terminate()
        out, error = process.communicate(timeout=10)
    require(not out and not error, "unexpected burst logging")
    with sqlite3.connect((root / "commands.db").as_uri() + "?mode=ro", uri=True) as journal:
        count = journal.execute("SELECT COUNT(*) FROM commands WHERE session=? AND completed IS NOT NULL",
                                (payload["sessionId"],)).fetchone()
        require(count == (1,) and journal.execute("SELECT state FROM host").fetchone() == ("null",),
                "burst created an additional result or lease")
    journal.close()
    print("Burst OK: one active, sixteen queued, excess unacknowledged, one durable result after reconnect")


def main():
    """Keep fixture secrets under the build directory and exercise only the isolated test peer."""
    binary = Path(sys.argv[1]).resolve()
    require(binary.name == "denbar-instance-test-peer.exe", "test peer required")
    with tempfile.TemporaryDirectory(dir=binary.parent) as work, socket.socket() as listener:
        root = Path(work)
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(12)
        url = f"wss://127.0.0.1:{listener.getsockname()[1]}/ws/instance"
        for invalid in [{"gateway": {"boxUrl": url}}, {"gateway": {"instanceUrl": url.replace("wss:", "ws:")}}]:
            (root / "role.json").write_text(json.dumps(invalid))
            rejected = subprocess.run([binary, "--check-role"], cwd=root, capture_output=True, timeout=5)
            require(rejected.returncode == 1 and not rejected.stdout, "invalid role accepted")
        context = credentials(root)
        (root / "role.json").write_text(json.dumps({"gameCode": "LAB_DESKTOP", "gateway": {"instanceUrl": url},
            "rootCertificate": "gateway-ca.pem", "host": {"assetId": "host", "privateIp": "192.0.2.1",
            "certificate": "host.pem", "privateKey": "host-key.pem"}}))
        subprocess.run([binary, "--check-role"], cwd=root, check=True)
        require(not (root / "commands.db").exists(), "preflight has side effects")
        subprocess.run([binary, "--enroll"], cwd=root, check=True)
        repeated = subprocess.run([binary, "--enroll"], cwd=root, capture_output=True, timeout=5)
        require(repeated.returncode == 1, "journal overwritten")
        (root / "instance.json").write_text(json.dumps({"assetId": "host", "gpuModel": "simulation",
            "privateIp": "192.0.2.1", "desktopVersion": "synthetic"}))
        verify_server_name(root, binary, listener)
        print("Preflight OK, repeat enrollment and wrong TLS server name rejected")
        command = {"v": 1, "type": "cmd.prepare", "ts": int(time.time() * 1000),
                   "payload": {"commandId": "01J00000000000000000000001", "sessionId": "01J00000000000000000000002",
                               "gameId": "LAB_DESKTOP", "pin": "0" + str(secrets.randbelow(1000)).zfill(3)}}
        frames = []
        for restart in [False, True]:
            exercise(root, binary, listener, context, frames, command, restart)
        versions = {frame["payload"]["instanceVersion"] for frame in frames if frame["type"] == "hello"}
        require(len(versions) == 1 and re.fullmatch(r"\d+\.\d+\.\d+", next(iter(versions))), "inconsistent instance version")
        print("Peer hello version", next(iter(versions)))
        print("mTLS WSS OK: 2 process starts, 4 receipts, durable rejection without negotiated capability")
        examples = published_commands(sys.argv[2]) if len(sys.argv) == 3 else []
        reconnect(root, binary, listener, context, frames, command, examples)
        saturated_redelivery(root, binary, listener, context, frames, command)
        if len(sys.argv) == 3:
            check_schema(sys.argv[2], frames)


if __name__ == "__main__":
    main()
