"""@file Loopback-only mTLS v1 smoke test with ephemeral identities and a synthetic gateway."""

import base64
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import socket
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
    for leaf in ["gateway", "host"]:
        openssl("req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=" + leaf,
                "-keyout", leaf + "-key.pem", "-out", leaf + ".csr")
        usage = "clientAuth" if leaf == "host" else "serverAuth\nsubjectAltName=IP:127.0.0.1"
        (root / "extensions").write_text("extendedKeyUsage=" + usage + "\n", encoding="ascii")
        openssl("x509", "-req", "-days", "1", "-in", leaf + ".csr", "-CA", "gateway-ca.pem",
                "-CAkey", "ca.key", "-CAcreateserial", "-extfile", "extensions", "-out", leaf + ".pem")
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(root / "gateway.pem", root / "gateway-key.pem")
    context.load_verify_locations(root / "gateway-ca.pem")
    context.verify_mode = ssl.CERT_REQUIRED
    return context


def upgrade(client):
    """Require the exact instance channel and a TLS-authenticated client."""
    headers = b""
    while not headers.endswith(b"\r\n\r\n"):
        chunk = client.recv(1)
        require(chunk and len(headers) < 8192, "incomplete upgrade")
        headers += chunk
    require(headers.startswith(b"GET /ws/instance HTTP/1.1\r\n") and client.getpeercert(), "wrong endpoint")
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


def check_schema(archive, frames):
    """Validate the captured wire and published examples using the checkout's AJV 2020 validator."""
    with ZipFile(archive) as bundle:
        schemas = {Path(name).name.removesuffix(".schema.json"): json.loads(bundle.read(name))
                   for name in bundle.namelist() if name.startswith("docs/protocol/schema/instance/")}
        examples = [json.loads(bundle.read(name)) for name in bundle.namelist()
                    if name.startswith("docs/protocol/examples/instance/")]
    script = """
const Ajv = require('ajv/dist/2020');
const ajv = new Ajv({strict:false});
const {schemas, frames} = JSON.parse(require('fs').readFileSync(0, 'utf8'));
for (const frame of frames) {
  if (!ajv.validate(schemas[frame.type], frame)) process.exit(1);
}
"""
    subprocess.run([os.environ["DENBAR_NATIVE_NODE"], "-e", script], check=True,
                   input=json.dumps({"schemas": schemas, "frames": frames + examples}).encode(), capture_output=True)
    print(f"Schema OK: {len(schemas)} published instance schemas, {len(examples)} examples, {len(frames)} wire frames")


def exercise(root, binary, listener, context, frames, command, restart):
    """Check correlation, redelivery, registration recovery, and independent heartbeat timers."""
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

            def reply(request):
                response = {"v": 1, "id": "01J" + secrets.token_hex(12).upper()[:23],
                            "type": request["type"] + ".result", "ts": int(time.time() * 1000),
                            "payload": {}, "re": request["id"], "code": 0, "msg": ""}
                send(client, response)
                frames.append(response)

            reply(hello)
            results = []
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
                    reply(frame)
                    pings.append(elapsed)
                elif kind == "health":
                    health.append(elapsed)
                    if len(health) == 2:
                        (root / "pause-health").touch()
                elif kind == "event":
                    require(frame["payload"]["kind"] == "SELF_CHECK_FAILED", "synthetic readiness")
                elif kind == "cmd.ack":
                    require(sent is not None and elapsed - sent < 5, "late or unexpected receipt")
                    require(frame["payload"]["commandId"] == command["payload"]["commandId"], "ack correlation")
                    sent = None
                elif kind == "cmd.result":
                    require(sent is None and frame["payload"]["reason"] == "capability_unavailable", "unsafe acceptance")
                    results.append(frame["payload"])
                else:
                    raise RuntimeError("unpublished message")
                if health and len(results) < 2 and sent is None and kind != "cmd.ack":
                    command["id"] = "01J" + secrets.token_hex(12).upper()[:23]
                    send(client, command)
                    frames.append(dict(command))
                    sent = elapsed
                if len(results) == 2 and (restart or (len(health) >= 2 and elapsed - health[1] > 16)):
                    break
            require(len(results) == 2 and results[0] == results[1], "result replay")
            if not restart:
                require(len(health) == 2 and 4.5 < health[1] - health[0] < 6.5, "health cadence")
                require(len(pings) >= 20 and all(0.7 < b - a < 1.6 for a, b in zip(pings, pings[1:])), "ping cadence")
                require(pings[-1] - health[-1] > 15, "independent ping")
                (root / "pause-health").unlink()
                print(f"Heartbeat OK: {len(pings)} pings, 2 health reports, >15s telemetry silence")
    finally:
        process.terminate()
        process.wait(timeout=10)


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
        (root / "role.json").write_text(json.dumps({"gateway": {"instanceUrl": url}}))
        subprocess.run([binary, "--check-role"], cwd=root, check=True)
        subprocess.run([binary, "--enroll"], cwd=root, check=True)
        (root / "instance.json").write_text(json.dumps({"assetId": "fixture", "gpuModel": "simulation",
            "privateIp": "192.0.2.1", "desktopVersion": "synthetic"}))
        context = credentials(root)
        command = {"v": 1, "type": "cmd.prepare", "ts": int(time.time() * 1000),
                   "payload": {"commandId": "01J00000000000000000000001", "sessionId": "01J00000000000000000000002",
                               "gameId": "LAB_DESKTOP", "pin": "0" + str(secrets.randbelow(1000)).zfill(3)}}
        frames = []
        for restart in [False, True]:
            exercise(root, binary, listener, context, frames, command, restart)
        print("mTLS WSS OK: 2 process starts, 4 receipts, durable rejection without negotiated capability")
        if len(sys.argv) == 3:
            check_schema(sys.argv[2], frames)


if __name__ == "__main__":
    main()
