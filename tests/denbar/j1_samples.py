"""@file Cross-check the synthetic D1 handoff and its provenance against native GoogleTest results."""

import argparse
import csv
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re
import xml.etree.ElementTree as xml
import zipfile


SAMPLES = Path(__file__).resolve().parents[2] / "docs" / "denbar" / "j1"


def check(ok, stage):
    """Reject unexpected data without echoing any input into diagnostics."""
    if not ok:
        raise ValueError(stage)


def unique(pairs):
    """Reject duplicate JSON fields at any depth in a fixture or exported record."""
    check(len(pairs) == len(dict(pairs)), "duplicate key")
    return dict(pairs)


def fixture(name):
    """Read a UTF-8 fixture, checking for duplicate JSON fields."""
    return json.loads((SAMPLES / name).read_bytes(), object_pairs_hook=unique)


def samples():
    """Verify every sample, with no enrollment, operational secrets or management route in box data."""
    files = sorted(path for path in SAMPLES.iterdir() if path.name not in {".gitattributes", "SHA256SUMS"})
    entries = []
    for path in files:
        data = path.read_bytes()
        check(not re.search(rb'(?i)(?:PRIVATE KEY|Authorization:|x-csrf-token|"(?:pin|token|password|attemptId|uploadUrl|downloadUrl)"\s*:|\b[A-Z]:[\\/]|192\.168\.|[?&]rikey=)', data), "unsafe sample data")
        check(b"\r" not in data, "noncanonical sample bytes")
        entries.append(f"{hashlib.sha256(data).hexdigest()}  {path.name}\n")
    check("".join(entries).encode() == (SAMPLES / "SHA256SUMS").read_bytes(), "digest manifest mismatch")
    local = fixture("instance.example.json")
    worksheet = fixture("media-registration.example.json")
    audit = fixture("desktop-audit.example.json")
    check(fixture("role.example.json") == {"gateway": {"instanceUrl": "wss://gateway.invalid/ws/instance"}}, "unapproved role")
    for field in ("assetId", "hostId", "privateIp", "httpPort", "httpsPort", "mediaSha256", "boxSource"):
        check(worksheet[field] == local[field], "mapping mismatch")
    check(local["assetId"] != local["hostId"] and local["privateIp"] == "192.0.2.1", "synthetic host required")
    check(audit["address"] == local["boxSource"] == "192.0.2.2", "unverified source")
    check(all(re.fullmatch("[A-F0-9]{64}", value) for value in (worksheet["mediaSha256"], worksheet["clientSha256"], local["managementSha256"])), "fingerprint")
    check(worksheet["clientSha256"] != worksheet["mediaSha256"] and not worksheet["dispatchAllowed"], "unapproved authority")
    check(not set(worksheet).intersection({"managementSha256", "userSid", "tester", "residueRoots"}), "private inventory in public mapping")
    check(worksheet["entry"] == {"gameId": "LAB_DESKTOP", "entryType": "desktop", "appId": "7608024", "version": local["desktopVersion"]}, "entry mismatch")
    check(worksheet["candidate"] == {"id": "LAB_1080P60", "codec": "hevc", "width": 1920, "height": 1080, "fps": 60,
          "bitrateKbps": 20000, "measured": False, "registeredByJava": False}, "unqualified profile")
    check(worksheet["encryption"] == {"scheme": "rtspenc", "controlV2": True, "video": True, "audio": True}, "encryption")
    discovery, catalog, launch = [xml.parse(SAMPLES / name).getroot() for name in ("serverinfo.xml", "applist.xml", "launch.xml")]
    for response in (discovery, catalog, launch):
        check(response.tag == "root" and response.get("status_code") == "200", "media rejection")
        check(len(set(child.tag for child in response)) == len(response), "duplicate XML element")
    for tag, key in (("uniqueid", "hostId"), ("LocalIP", "privateIp"), ("ExternalPort", "httpPort"), ("HttpsPort", "httpsPort")):
        check(discovery.findtext(tag) == str(local[key]), "discovery mismatch")
    check(discovery.findtext("PairStatus") == "0" and int(discovery.findtext("ServerCodecModeSupport")) & 256, "discovery evidence")
    check([node.text for node in catalog.findall("App/ID")] == ["7608024"] and len(catalog.findall("App")) == 1, "catalog")
    target = f"rtspenc://{local['privateIp']}:{local['httpPort'] + 21}"
    check(launch.findtext("sessionUrl0") == target and launch.findtext("gamesession") == "1", "encrypted launch")
    check(all(re.fullmatch("[0-7][0-9A-HJKMNP-TV-Z]{25}", audit[k]) for k in ("sessionId", "commandId", "boot", "leaseId")), "invalid identifier")
    start, deadline, limit = [datetime.fromisoformat(audit[k].replace("Z", "+00:00")) for k in ("observedAt", "windowDeadline", "expiresAt")]
    check(1 <= audit["ttlSeconds"] == (deadline - start).total_seconds() <= 120 and deadline <= limit, "window expiry")
    check(audit["waiting"] == {"http": 201, "body": {"status": "waiting"}}, "window admission")
    check(audit["order"] == ["durable receipt", "cmd.ack", "validated context", "durable deadline", "201 waiting", "window_open",
          "window_open acknowledged", "cmd.result success", "native pairing", "paired", "named_certs checked", "authorized", "authorized acknowledged"], "receipt order")
    check(audit["replay"] == {"deliveries": 3, "envelopes": 3, "journalReopens": 1, "windowPosts": 1, "deadlineExtended": False}, "replay")
    uuid = audit["paired"]["clientUuid"]
    check(uuid and audit["paired"]["status"] == "paired" and audit["paired"]["entryType"] == audit["entryType"] == "desktop", "paired identity")
    check(audit["listed"] == {"status": True, "named_certs": [{"name": audit["sessionId"], "uuid": uuid, "enabled": True,
          "entryType": "desktop", "certificateSha256": worksheet["clientSha256"]}]}, "client trust")
    check(audit["separateSimulatedStream"] == [{"kind": "CLIENT_CONNECTED", "reason": "enet_control"},
          {"kind": "FIRST_FRAME", "reason": "complete_video_send"}] and not audit["physicalPresentationVerified"], "stream provenance")
    end = audit["exit"]
    check(end["delete"] == {"sessionId": audit["sessionId"]} and end["unpair"] == {"uuid": uuid}, "withdrawal scope")
    check(end["status"] and end["listedAfterReload"] == {"status": True, "named_certs": []} and end["oldCertificateXmlStatus"] == 401, "revocation proof")
    check(not end["connected"] and end["streams"] == 0 and end["inputsIdle"] and not end["saveRequired"] and
          end["appClosePosts"] == 1 and end["appId"] == "0" and not end["reusable"], "D1 isolation")
    return len(files)


def scenario_rows():
    """Load the reviewed mapping of scenario IDs to native tests."""
    with (SAMPLES / "cases.tsv").open(encoding="utf-8", newline="") as source:
        cases = list(csv.DictReader(source, delimiter="\t"))
    check(len({row["case"] for row in cases}) == len(cases) >= 27, "incomplete case matrix")
    return cases


def passed_case(root, name):
    """Require an unambiguous completed GoogleTest case, including its execution status."""
    suite, test = name.split(".")
    cases = root.findall(f"./testsuite[@name='{suite}']/testcase[@name='{test}']")
    check(len(cases) == 1 and cases[0].get("status") == "run" and cases[0].get("result") == "completed" and
          not any(cases[0].find(tag) is not None for tag in ("failure", "error", "skipped")), "missing passing test for " + name)
    return cases[0]


def transport_evidence(path):
    """Accept only the explicit allowlist from a completed, passing loopback test."""
    root = path if isinstance(path, xml.Element) else xml.parse(path).getroot()
    check(root.tag == "testsuites" and root.get("failures") == "0" and root.get("errors") == "0", "failed native XML run")
    test = passed_case(root, "DenbarPairingWindowWire.InstanceReplayAcrossRestartOpensOneRealWindowThenDeniesOldClient")
    properties = test.findall("./properties/property[@name='j1Evidence']")
    check(len(properties) == 1, "missing transport evidence")
    data = json.loads(properties[0].get("value", ""), object_pairs_hook=unique)
    check(isinstance(data, dict) and isinstance(data.get("runId"), str) and re.fullmatch("[A-Fa-f0-9]{32}", data["runId"]), "synthetic run id")
    check(isinstance(data.get("events"), list) and len(data["events"]) == 2 and
          all(isinstance(event, dict) and "utcMs" in event for event in data["events"]), "missing event data")
    first, second = [item["utcMs"] for item in data["events"]]
    check(type(first) is type(second) is int and 0 < first <= second < 10**14, "event clock")
    expected = {
        "scope": "loopback, synthetic audio and video, no hardware qualification",
        "requested": {"codec": "hevc", "width": 1920, "height": 1080, "targetFps": 60, "bitrateKbps": 20000},
        "encoderConfiguration": None, "windowPosts": 1, "windowReports": 1, "authorizations": 1, "runId": data["runId"],
        "events": [{"kind": "CLIENT_CONNECTED", "reason": "enet_control", "utcMs": first},
                   {"kind": "FIRST_FRAME", "reason": "complete_video_send", "utcMs": second}],
        "streamsBefore": 1, "inputsIdleBefore": False, "frameBeforeAudio": False, "frameAfterVideo": True,
        "closeWindows": 1, "unpairs": 1, "closeApps": 1, "oldApplistXmlStatus": 401, "oldServerinfoXmlStatus": 401,
        "clientsAfter": 0, "streamsAfter": 0, "inputsIdleAfter": True, "appIdAfter": "0", "available": False,
    }
    check(json.dumps(data, sort_keys=True) == json.dumps(expected, sort_keys=True), "unexpected transport evidence")
    return expected


def peer_bundle(report, destination):
    """Bundle only reviewed peer fixtures and the allowlisted transport record from one complete run."""
    samples()
    root = xml.parse(report).getroot()
    evidence = transport_evidence(root)
    for row in scenario_rows():
        passed_case(root, row["test"])
    names = ("applist.xml", "cases.tsv", "desktop-audit.example.json", "launch.xml", "media-registration.example.json", "serverinfo.xml")
    files = {name: (SAMPLES / name).read_bytes() for name in names}
    files["README.md"] = (SAMPLES.parent / "j1-peer-brief.md").read_text(encoding="utf-8").encode()
    files["j1-loopback.json"] = (json.dumps(evidence, indent=2) + "\n").encode()
    files["SHA256SUMS"] = "".join(f"{hashlib.sha256(files[name]).hexdigest()}  {name}\n" for name in sorted(files)).encode()
    with zipfile.ZipFile(destination, "x") as archive:
        for name in sorted(files):
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            archive.writestr(info, files[name], compress_type=zipfile.ZIP_DEFLATED)


def main():
    """Require successful named tests from this run, never just a list of registered tests."""
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", type=Path, nargs="+")
    parser.add_argument("--transport-xml", type=Path)
    parser.add_argument("--transport-out", type=Path)
    parser.add_argument("--peer-bundle", type=Path, help="create a sanitized peer ZIP from a full passing XML report")
    args = parser.parse_args()
    check(not (args.transport_out or args.peer_bundle) or args.transport_xml, "native XML required for transport export")
    count = samples()
    cases = scenario_rows()
    passed = set()
    for name in args.logs:
        log = name.read_text(encoding="utf-8", errors="replace")
        check("[  PASSED  ]" in log and "[  FAILED  ]" not in log, "incomplete or failing native run")
        passed.update(re.findall(r"^\[ +OK \] ([\w.]+) \(", log, re.MULTILINE))
    for row in cases:
        check(row["test"] in passed, "missing passing test for " + row["case"])
    if args.transport_xml:
        evidence = transport_evidence(args.transport_xml)
        if args.peer_bundle:
            peer_bundle(args.transport_xml, args.peer_bundle)
        if args.transport_out:
            with args.transport_out.open("x", encoding="utf-8", newline="\n") as output:
                output.write(json.dumps(evidence, indent=2) + "\n")
        print("J1 encrypted transport and targeted teardown verified, synthetic capture only")
    print(f"J1 fixture checks passed: {count} files, {len(cases)} scenarios with passing native coverage")


if __name__ == "__main__":
    main()
