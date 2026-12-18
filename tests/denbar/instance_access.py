"""@file Exercise the instance-access-r1 preflight and isolated simulator with a local mTLS gateway."""

from contextlib import closing, contextmanager
from copy import deepcopy
import json
from pathlib import Path
import secrets
import select
import socket
import sqlite3
import ssl
import stat
import subprocess
import sys
import tempfile
import time

from instance_interop import credentials, new_id, receive, reply, require, send, stop_peer, upgrade, validate_frames
from instance_contract import ACCESS, schemas, verified


def provision(root, port):
    """Issue per-test credentials under non-default names relative to the instance role."""
    server = credentials(root)
    (root / "host.pem").rename(root / "instance.crt")
    (root / "host-key.pem").rename(root / "instance.key")
    (root / "gateway-ca.pem").rename(root / "root.crt")
    with (root / "instance.crt").open("ab") as chain:
        chain.write((root / "root.crt").read_bytes())
    role = {"gameCode": "simulator-game", "rootCertificate": "root.crt",
            "gateway": {"instanceUrl": f"wss://localhost:{port}/ws/instance"},
            "host": {"assetId": "host", "privateIp": "198.18.0.1",
                     "certificate": "instance.crt", "privateKey": "instance.key"}}
    return server, role


def preflight(binary, root, role):
    """Reject missing, mismatched, unsafe or wrong-purpose identities without opening a connection."""
    role_path = root / "role.json"

    def verify(candidate, accepted, label):
        role_path.write_text(json.dumps(candidate), encoding="utf-8")
        result = subprocess.run([binary, "--check-role"], cwd=root, capture_output=True, timeout=5)
        require(result.returncode == (0 if accepted else 1), "role check: " + label)
        require(not result.stderr or result.stderr.strip() == b"Instance initialization failed", "unsafe diagnostic")
        require(not result.stdout or (accepted and result.stdout.strip() == b"instanceUrl valid"), "unsafe preflight output")
        require(not any(root.glob("*.db")) and not (root / "journal.key").exists()
                and not (root / "v1-simulator.key").exists(), "preflight writes state")

    verify(role, True, "instance-only role")
    failures = [
        ("host.assetId", "Host"), ("host.assetId", ""), ("host.assetId", "host\u0000other"),
        ("host.privateIp", "127.0.0.1"), ("host.privateIp", "198.18.0.01"),
        ("host.certificate", "missing.crt"), ("host.privateKey", "gateway-key.pem"),
        ("rootCertificate", "instance.crt"), ("rootCertificate", "missing.crt"),
        ("host.certificate", "../instance.crt"), ("host.privateKey", str(root / "instance.key")),
        ("host.privateKey", "instance.key:stream"), ("gameCode", None), ("gameCode", "  "),
        ("gateway.instanceUrl", "wss://localhost:<PORT>/ws/instance"),
        ("gateway.instanceUrl", "wss://localhost:443/ws/box"),
        ("gateway.instanceUrl", "ws://localhost:443/ws/instance"),
        ("gateway.instanceUrl", "wss://gateway.invalid/ws/instance"),
        ("gateway.instanceUrl", "wss://localhost:443/ws/instance?auth=invalid"),
        ("gateway.instanceUrl", "wss://localhost:0/ws/instance"),
        ("gateway.instanceUrl", "wss://localhost:65536/ws/instance"),
    ]
    for key, value in failures:
        bad = deepcopy(role)
        obj = bad
        for parent in key.split(".")[:-1]:
            obj = obj[parent]
        obj[key.split(".")[-1]] = value
        verify(bad, False, key)
    bad = deepcopy(role)
    bad["host"].update(assetId="gateway", certificate="gateway.pem", privateKey="gateway-key.pem")
    verify(bad, False, "server-only leaf")
    subprocess.run(["openssl", "pkey", "-in", "instance.key", "-aes256", "-passout", "stdin", "-out", "locked.key"],
                   cwd=root, input=secrets.token_hex(25).encode() + b"\n", capture_output=True, check=True, timeout=5)
    locked = deepcopy(role)
    locked["host"]["privateKey"] = "locked.key"
    verify(locked, False, "encrypted key without interactive input")
    verify({"gateway": role["gateway"]}, False, "legacy gateway-only role")
    verify({**role, "box": {}}, False, "mixed role")
    verify(role, True, "restored role")
    print(f"Role preflight passed: 2 valid, {len(failures) + 4} rejected, no journal writes")


def enroll(root, binary):
    """Only a fresh, explicitly marked simulation may acquire a dedicated journal."""
    for expected in [0, 1]:
        result = subprocess.run([binary, "--enroll-v1"], cwd=root, capture_output=True, timeout=5)
        require(result.returncode == expected, "isolated enrollment must succeed exactly once")
    require((root / "v1-simulator.db").exists() and (root / "v1-simulator.key").exists()
            and not (root / "commands.db").exists(), "journal isolation")


@contextmanager
def peer(root, binary):
    """Check for an orderly interruptible shutdown and never echo child diagnostics."""
    child = subprocess.Popen([binary, "--simulate-v1"], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        yield child
        stop_peer(root, child)
    finally:
        if child.poll() is None:
            child.terminate()
        output = child.communicate(timeout=10)
        require(not any(output), "unexpected child diagnostics")


def incoming(listener):
    """Accept only a bounded local test connection."""
    raw, remote = listener.accept()
    require(remote[0] == "127.0.0.1", "unexpected source")
    raw.settimeout(6)
    return raw


def handshakes(root, binary, listener, server, role, frames):
    """Exercise both TLS directions, HTTP upgrade failure and a host CA distinct from the gateway CA."""
    with tempfile.TemporaryDirectory(dir=root) as work:
        other = Path(work)
        untrusted = credentials(other)
        wrong_name = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        wrong_name.load_cert_chain(root / "wrong-name.pem", root / "wrong-name-key.pem")
        separate_ca = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        separate_ca.load_cert_chain(root / "gateway.pem", root / "gateway-key.pem")
        separate_ca.load_verify_locations(other / "gateway-ca.pem")
        separate_ca.verify_mode = ssl.CERT_REQUIRED
        for context in [untrusted, wrong_name, separate_ca]:
            with peer(root, binary), incoming(listener) as raw:
                try:
                    with context.wrap_socket(raw, server_side=True):
                        raise RuntimeError("unexpected mTLS success")
                except ssl.SSLError as error:
                    require("ALERT" in error.reason or "CERTIFICATE_VERIFY_FAILED" in error.reason,
                            "not a certificate failure")
        with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
            require(client.recv(4096).startswith(b"GET /ws/instance "), "unexpected path")
            client.sendall(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
            require(client.recv(1) == b"", "frame on rejected upgrade")
        # The same server that just rejected our original leaf must accept a separate host PKI.
        independent_roots(binary, listener, root, other, separate_ca, role, frames)
    print("Rejected wrong server CA, hostname, client CA and HTTP handshake")


def greeting(client, last, frames):
    """Check the unique simulator inventory and the last durable result."""
    upgrade(client)
    hello = receive(client)
    frames.append(hello)
    body = hello["payload"]
    require(hello["type"] == "hello" and body["assetId"] == "host" and body["privateIp"] == "198.18.0.1"
            and body["gpuModel"] and body["instanceVersion"] == "0.2.0"
            and body["games"] == [{"gameId": "simulator-game", "version": "v1"}]
            and body.get("lastCompletedCommandId") == last, "incorrect hello or completion recovery")
    return hello


def registration(root, binary, listener, server, frames):
    """A stale reference must not start telemetry, and a rejected registration must reconnect."""
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        greeting(client, None, frames)
        client.sendall(b"\x82\x01\x00")
        require(client.recv(1) == b"", "binary frame not rejected")
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        greeting(client, None, frames)
        send(client, command("prepare", new_id()))
        require(client.recv(1) == b"", "command before registration")
    require(checkpoint(root)["prepareCount"] == 0, "premature effect")
    with peer(root, binary):
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            hello = greeting(client, None, frames)
            reply(client, {**hello, "id": new_id()}, frames)
            repeated = receive(client)
            require(repeated == hello, "hello retry mutated or bypassed correlation")
            frames.append(repeated)
            denied = {"v": 1, "id": new_id(), "type": "hello.result", "re": hello["id"],
                      "code": 1001, "msg": "rejected", "payload": None, "ts": int(time.time() * 1000)}
            send(client, denied)
            frames.append(denied)
            require(client.recv(1) == b"", "rejected hello accepted")
        for minimum in [0.8, 1.65]:
            started = time.monotonic()
            with server.wrap_socket(incoming(listener), server_side=True) as client:
                require(minimum <= time.monotonic() - started < minimum * 2 + 1, "backoff not increasing")
                again = greeting(client, None, frames)
                require(again["id"] != hello["id"], "stale greeting on new connection")
                if minimum < 1:
                    client.sendall(b"\x88\x02\x03\xe9")
                    require(client.recv(2)[0] == 0x88, "close 1001 not handled")
    print("Registration passed: binary and early commands rejected, unchanged retry, stale reference ignored,"
          " refusal, close 1001, increasing backoff")


def command(kind, session=None, age=0):
    """Create a synthetic business command, independent of the published structure examples."""
    body = {"commandId": new_id()}
    if session:
        body["sessionId"] = session
    if kind == "prepare":
        body.update(gameId="simulator-game", pin="0" + str(secrets.randbelow(1000)).zfill(3))
    return {"v": 1, "type": "cmd." + kind, "ts": int(time.time() * 1000) - age, "id": new_id(), "payload": body}


class Wire:
    """Collect only bounded in-memory v1 traffic and reply to every heartbeat."""

    def __init__(self, client, frames, last=None, healthy=True):
        self.client, self.frames = client, frames
        self.health = []
        self.pings = []
        self.timing = None
        reply(client, greeting(client, last, frames), frames)
        self.verdict(healthy)

    def next(self, kind, timeout=7):
        """Allow only known unsolicited notifications while awaiting a response."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            frame = receive(self.client)
            self.frames.append(frame)
            actual = frame["type"]
            require(actual in {"ping", "health", "event", "cmd.ack", "cmd.result"}
                    and set(frame) == {"v", "id", "type", "ts", "payload"}, "unexpected message or response fields")
            if actual == "ping":
                self.pings.append(time.monotonic())
                reply(self.client, frame, self.frames)
            elif actual == "health":
                self.health.append(time.monotonic())
            if actual == kind:
                return frame["payload"]
            require(actual in {"ping", "health"}, "out-of-sequence message")
        raise RuntimeError("missing " + kind)

    def verdict(self, passed):
        """Compare the self-check result independently of the media process bit."""
        require(self.next("event")["kind"] == ("SELF_CHECK_PASSED" if passed else "SELF_CHECK_FAILED"),
                "unexpected self-check")

    def fresh(self, at):
        """Model the gateway's default freshness rule from received health, independently of pings."""
        return bool(self.health) and 0 <= at - self.health[-1] < 15

    def submit(self, request, failure=None, copies=1):
        """Check that the receipt precedes the result, including a fresh envelope for a duplicate."""
        start = time.monotonic()
        cid = request["payload"]["commandId"]
        for i in range(copies):
            delivery = dict(request, id=new_id()) if i else request
            self.frames.append(delivery)
            send(self.client, delivery)
        for _ in range(copies if failure != "command_conflict" else 0):
            require(self.next("cmd.ack") == {"commandId": cid} and time.monotonic() - start < 5, "receipt or deadline")
        received = time.monotonic()
        if failure == "command_conflict":
            self.verdict(False)
        for _ in range(copies):
            body = self.next("cmd.result")
            require(body["commandId"] == cid and body["success"] is (failure is None)
                    and body.get("reason") == failure, "incorrect result")
        finished = time.monotonic()
        require(finished - start < (90 if request["type"] == "cmd.prepare" else 600), "result deadline")
        self.timing = (round((received - start) * 1000, 2), round((finished - start) * 1000, 2))
        return cid


def checkpoint(root):
    """Inspect only the finite simulator state, never a secret or the media store."""
    with closing(sqlite3.connect((root / "v1-simulator.db").as_uri() + "?mode=ro", uri=True)) as db:
        state = json.loads(db.execute("SELECT state FROM host").fetchone()[0])
    return state


def journal_guards(root, binary, listener, server, frames):
    """Reject a Windows read-only simulator file and a second writer before either reaches the gateway."""
    def reject_start():
        result = subprocess.run([binary, "--simulate-v1"], cwd=root, capture_output=True, timeout=5)
        require(result.returncode == 1 and not result.stdout and not select.select([listener], [], [], 0)[0],
                "unavailable simulator storage reached the gateway")

    journal = root / "v1-simulator.db"
    original = journal.read_bytes()
    mode = journal.stat().st_mode
    try:
        journal.chmod(stat.S_IREAD)
        require(journal.stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY, "missing read-only attribute")
        reject_start()
        require(journal.read_bytes() == original, "read-only startup changed the database")
    finally:
        journal.chmod(mode)
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames)
        reject_start()
        wire.next("ping")
    require(checkpoint(root)["prepareCount"] == 0, "unexpected simulator work")
    print("Read-only database and duplicate writer rejected before connection, original peer available")


def independent_roots(binary, listener, gateway, issuer, server, role, frames):
    """Keep the gateway root separate from the host chain across a restart under a Unicode working directory."""
    root = issuer / "实例 目录"
    files = root / "本场 资料"
    files.mkdir(parents=True)
    identity = deepcopy(role)
    for fields, key, name, sources in [
        (identity, "rootCertificate", "根.crt", [gateway / "root.crt"]),
        (identity["host"], "certificate", "主机.crt", [issuer / "host.pem", issuer / "gateway-ca.pem"]),
        (identity["host"], "privateKey", "主机.key", [issuer / "host-key.pem"]),
    ]:
        target = files / name
        target.write_bytes(b"".join(path.read_bytes() for path in sources))
        fields[key] = target.relative_to(root).as_posix()
    (root / "role.json").write_text(json.dumps(identity, ensure_ascii=False), encoding="utf-8")
    enroll(root, binary)
    names = []
    server.set_servername_callback(lambda _, name, context: names.append(name))
    session = new_id()
    prepare = command("prepare", session)
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        last = Wire(client, frames).submit(prepare, copies=2)
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames, last)
        wire.submit(dict(prepare, id=new_id()))
        wire.submit(command("recycle", session))
        wire.submit(command("restore"))
    final = checkpoint(root)
    require(names == ["localhost", "localhost"] and final["phase"] == "idle"
            and final["prepareCount"] == final["recycleCount"] == final["imageGeneration"] == 1,
            "host chain, SNI or durable command binding")
    print("Independent CAs, Unicode relative paths, SNI and one effect across restart passed")


def lifecycle(root, binary, listener, server, frames):
    """Prove an isolated full cycle, 15 s telemetry outage, restart replay and conflict quarantine."""
    initial = checkpoint(root)
    require(initial["phase"] == "idle" and initial["imageGeneration"] == 0, "bad enrollment")
    session = new_id()
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames)
        require(len(wire.health) == 1 and len(wire.pings) == 1, "missing initial telemetry")
        require(wire.next("health")["sunshineRunning"] and 4.7 < wire.health[1] - wire.health[0] < 6.5,
                "health cadence")
        for flag in ["media-stopped", "no-console", "unwritable", "legacy-trust"]:
            marker = root / flag
            marker.touch()
            if flag == "media-stopped":
                require(not wire.next("health")["sunshineRunning"], "wrapper mistaken for media")
            wire.verdict(False)
            wire.submit(command("prepare", new_id()), "self_check_failed")
            marker.unlink()
            if flag == "media-stopped":
                require(wire.next("health")["sunshineRunning"], "missing media transition")
            wire.verdict(True)
        # A failed local observation must withhold telemetry as well as new work.
        unknown = root / "probe-unavailable"
        unknown.touch()
        wire.verdict(False)
        count = len(wire.health)
        wire.submit(command("prepare", new_id()), "self_check_failed")
        wire.next("ping")
        require(len(wire.health) == count, "fabricated observation")
        unknown.unlink()
        wire.verdict(True)
        require(len(wire.health) > count, "missing recovered observation")
        # Suppress telemetry without changing the synthetic host or producing a second failure signal.
        marker = root / "pause-health"
        marker.touch()
        wire.next("ping")
        wire.next("ping")
        wire.submit(command("prepare", new_id()), "self_check_failed")
        marker.unlink()
        require(wire.next("health")["sunshineRunning"], "healthy simulator lost its media process")
        prepare = command("prepare", session)
        delay = root / "slow-command"
        delay.touch()
        last = wire.submit(prepare, copies=2)
        measured = {"prepare": wire.timing}
        delay.unlink()
        marker.touch()
        count, beats = len(wire.health), len(wire.pings)
        require(wire.fresh(wire.health[-1] + 14.999) and not wire.fresh(wire.health[-1] + 15),
                "health deadline boundary")
        paused = time.monotonic()
        while time.monotonic() - paused < 15.05:
            wire.next("ping")
            require(len(wire.health) == count, "telemetry pause not effective")
        intervals = [b - a for a, b in zip(wire.pings, wire.pings[1:])]
        print(f"Health pause {time.monotonic()-paused:.2f} s, {len(wire.pings)-beats} pings,"
              f" ping intervals {min(intervals):.2f} to {max(intervals):.2f} s")
        require(len(wire.pings) - beats >= 14 and all(0.90 < elapsed < 1.65 for elapsed in intervals),
                "independent ping cadence")
        require(not wire.fresh(time.monotonic()), "stale health after continuous pings")
        marker.unlink()
        require(wire.next("health")["sunshineRunning"], "incorrect resumed media state")
        require(len(wire.health) > count and wire.fresh(time.monotonic()), "missing resumed health")
    # The Windows process owns the SQLite writer exclusively until it has stopped.
    active = checkpoint(root)
    require(active["phase"] == "prepared" and active["session"] == session and active["prepareCount"] == 1,
            "lost or duplicated active session")
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames, last)
        retry = deepcopy(prepare)
        retry["id"] = new_id()
        retry["payload"].update(downloadUrl=None, incrementalDownloadUrls=None)
        wire.submit(retry)
        recycle = command("recycle", session)
        marker.touch()
        wire.next("ping")
        wire.next("ping")
        wire.submit(recycle)
        measured["recycle"] = wire.timing
        marker.unlink()
        wire.next("health")
        wire.submit(recycle)
        restore = command("restore")
        last = wire.submit(restore)
        measured["restore"] = wire.timing
    restored = checkpoint(root)
    require(restored["phase"] == "idle" and restored["prepareCount"] == restored["recycleCount"] == 1
            and restored["imageGeneration"] == 1 and restored["bootId"] != initial["bootId"]
            and "session" not in restored, "partial cleanup reported as restore")
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames, last)
        wire.submit(restore)
        wire.submit({**prepare, "id": new_id(), "payload": {**prepare["payload"], "sessionId": new_id()}},
                    "command_conflict")
        wire.submit(command("prepare", new_id()), "reconciliation_required")
    held = checkpoint(root)
    require(held["phase"] == "quarantined" and held["imageGeneration"] == 1, "conflict not held")
    for name, (ack, result) in measured.items():
        print(f"Simulator {name}: receipt {ack:.2f} ms, result {result:.2f} ms")
    print("Simulation passed: five readiness faults, health-only outage without a self-check change,"
          " ongoing pings and recycle, one prepare/recycle/restore,"
          " two restarts, conflict quarantine")


def dropped_result(root, binary, listener, server, frames):
    """Lose a successful result in flight and recover it via hello and redelivery on the same process."""
    request = command("prepare", new_id())
    delay = root / "slow-command"
    delay.touch()
    with peer(root, binary):
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            wire = Wire(client, frames)
            send(client, request)
            frames.append(request)
            require(wire.next("cmd.ack")["commandId"] == request["payload"]["commandId"], "receipt before disconnect")
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            delay.unlink()
            wire = Wire(client, frames, request["payload"]["commandId"])
            wire.submit({**request, "id": new_id()})
            wire.submit(command("recycle", request["payload"]["sessionId"]))
            wire.submit(command("restore"))
            expired = command("prepare", new_id(), 90000)
            wire.submit(expired, "command_expired")
            wire.verdict(False)
            wire.submit({**expired, "id": new_id(), "ts": int(time.time() * 1000)}, "command_expired")
    state = checkpoint(root)
    require(state["phase"] == "quarantined" and state["prepareCount"] == state["recycleCount"] == state["imageGeneration"] == 1,
            "lost result duplicated the effect or refreshed a deadline")
    print("Lost result recovered on reconnect, expired result immutable after redelivery")


def dropped_queue(root, binary, listener, server, frames):
    """A second acknowledged command still queued on disconnect requires reconciliation, not execution."""
    session = new_id()
    prepare = command("prepare", session)
    recycle = command("recycle", session)
    delay = root / "slow-command"
    delay.touch()
    with peer(root, binary):
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            wire = Wire(client, frames)
            for request in (prepare, recycle):
                send(client, request)
                frames.append(request)
                require(wire.next("cmd.ack") == {"commandId": request["payload"]["commandId"]}, "queued receipt")
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            delay.unlink()
            wire = Wire(client, frames, prepare["payload"]["commandId"], healthy=False)
            wire.submit({**prepare, "id": new_id()})
            wire.submit({**recycle, "id": new_id()}, "reconciliation_required")
    state = checkpoint(root)
    require(state["phase"] == "quarantined" and state["prepareCount"] == 1 and not state["recycleCount"]
            and not state["imageGeneration"], "queue loss was mistaken for cleanup")
    print("Disconnect after two receipts: one durable prepare, queued recycle held for reconciliation")


def inflight_conflict(root, binary, listener, server, frames):
    """An immediate disconnect must not erase a conflicting delivery queued behind a slow effect."""
    request = command("prepare", new_id())
    altered = deepcopy(request)
    altered["id"] = new_id()
    altered["payload"]["sessionId"] = new_id()
    delay = root / "slow-command"
    delay.touch()
    with peer(root, binary):
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            wire = Wire(client, frames)
            send(client, request)
            frames.append(request)
            wire.next("cmd.ack")
            send(client, altered)
            frames.append(altered)
            wire.verdict(False)
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            delay.unlink()
            wire = Wire(client, frames, request["payload"]["commandId"], healthy=False)
            wire.submit({**request, "id": new_id()}, "reconciliation_required")
    state = checkpoint(root)
    require(state["phase"] == "quarantined" and not state["prepareCount"], "conflict disappeared after disconnect")
    print("In-flight conflict held before execution and preserved after disconnect")


def interrupted(root, binary, listener, server, frames):
    """Kill an isolated test child after ACK and prove startup never turns that receipt into another action."""
    enrollment = checkpoint(root)
    require(enrollment["phase"] == "idle", "bad crash fixture")
    delay = root / "slow-command"
    delay.touch()
    request = command("prepare", new_id())
    process = subprocess.Popen([binary, "--simulate-v1"], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        with server.wrap_socket(incoming(listener), server_side=True) as client:
            wire = Wire(client, frames)
            send(client, request)
            frames.append(request)
            require(wire.next("cmd.ack")["commandId"] == request["payload"]["commandId"], "missing crash receipt")
            process.terminate()
    finally:
        delay.unlink()
        if process.poll() is None:
            process.terminate()
        require(not any(process.communicate(timeout=8)), "crash diagnostic")
    with peer(root, binary), server.wrap_socket(incoming(listener), server_side=True) as client:
        wire = Wire(client, frames, healthy=False)
        wire.submit({**request, "id": new_id()}, "reconciliation_required")
    state = checkpoint(root)
    require(state["phase"] == "quarantined" and state["prepareCount"] == 0, "unfinished receipt re-executed")
    print("Crash after durable ACK passed: no repeated effect, reconciliation required")


def reject_reuse(root, binary, role):
    """A new asset address, gateway, root, client identity or mixed state cannot reuse this enrollment."""
    def rejected():
        result = subprocess.run([binary, "--simulate-v1"], cwd=root, capture_output=True, timeout=4)
        require(result.returncode == 1 and not result.stdout, "cross-enrollment simulator")

    for group, field, value in [("host", "privateIp", "198.18.0.2"), ("gateway", "instanceUrl", "wss://localhost:1/ws/instance")]:
        candidate = deepcopy(role)
        candidate[group][field] = value
        (root / "role.json").write_text(json.dumps(candidate))
        rejected()
    (root / "role.json").write_text(json.dumps({**role, "gameCode": "LAB_DESKTOP"}))
    rejected()
    (root / "role.json").write_text(json.dumps(role))
    for marker in ["commands.db", "instance.json"]:
        (root / marker).touch()
        rejected()
        (root / marker).unlink()
    with tempfile.TemporaryDirectory(dir=root) as work:
        other = Path(work)
        credentials(other)
        replacement = deepcopy(role)
        replacement["host"].update(certificate=other.name + "/host.pem", privateKey=other.name + "/host-key.pem")
        (root / "role.json").write_text(json.dumps(replacement))
        rejected()
        (root / "role.json").write_text(json.dumps({**role, "rootCertificate": other.name + "/gateway-ca.pem"}))
        rejected()
    (root / "role.json").write_text(json.dumps(role))
    key = root / "v1-simulator.key"
    backup = key.rename(root / "paused.key")
    try:
        rejected()
        key.write_bytes(secrets.token_bytes(32))
        rejected()
    finally:
        backup.replace(key)
    print("Rejected 9 enrollment changes, missing or incorrect journal authentication and mixed stores")


def main():
    """Run only a peer explicitly compiled for an isolated loopback window."""
    binary = Path(sys.argv[1]).resolve()
    require(binary.name == "denbar-instance-test-peer.exe", "test peer required")
    with tempfile.TemporaryDirectory(dir=binary.parent) as temp, socket.socket() as listener:
        root = Path(temp)
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(8)
        server, role = provision(root, listener.getsockname()[1])
        preflight(binary, root, role)
        enroll(root, binary)
        reject_reuse(root, binary, role)
        frames = []
        journal_guards(root, binary, listener, server, frames)
        handshakes(root, binary, listener, server, role, frames)
        registration(root, binary, listener, server, frames)
        lifecycle(root, binary, listener, server, frames)
        for exercise in [interrupted, dropped_result, dropped_queue, inflight_conflict]:
            with tempfile.TemporaryDirectory(dir=binary.parent) as work:
                clean = Path(work)
                gateway, identity = provision(clean, listener.getsockname()[1])
                (clean / "role.json").write_text(json.dumps(identity))
                enroll(clean, binary)
                exercise(clean, binary, listener, gateway, frames)
        with verified(ACCESS) as package:
            validate_frames(schemas(package), frames)
        print(f"AJV 2020 passed: {len(frames)} valid v1 loopback frames, no lab traffic")


if __name__ == "__main__":
    main()
