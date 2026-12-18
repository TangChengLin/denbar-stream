"""@file Cross-check the synthetic D1 handoff and its provenance against native GoogleTest results."""

import csv
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as xml


SAMPLES = Path(__file__).resolve().parents[2] / "docs" / "denbar" / "j1"


def check(ok, stage):
    """Reject unexpected data without echoing any input into diagnostics."""
    if not ok:
        raise ValueError(stage)


def fixture(name):
    """Read a UTF-8 fixture, checking for duplicate JSON fields."""
    def unique(pairs):
        """Parse one object with unambiguous fields."""
        check(len(pairs) == len(dict(pairs)), "duplicate key")
        return dict(pairs)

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


def main():
    """Require successful named tests from this run, never just a list of registered tests."""
    count = samples()
    with (SAMPLES / "cases.tsv").open(encoding="utf-8", newline="") as source:
        cases = list(csv.DictReader(source, delimiter="\t"))
    check(len({row["case"] for row in cases}) == len(cases) >= 26, "incomplete case matrix")
    check(len(sys.argv) > 1, "supply at least one native GoogleTest log")
    passed = set()
    for name in sys.argv[1:]:
        log = Path(name).read_text(encoding="utf-8", errors="replace")
        check("[  PASSED  ]" in log and "[  FAILED  ]" not in log, "incomplete or failing native run")
        passed.update(re.findall(r"^\[ +OK \] ([\w.]+) \(", log, re.MULTILINE))
    for row in cases:
        check(row["test"] in passed, "missing passing test for " + row["case"])
    print(f"J1 fixture checks passed: {count} files, {len(cases)} scenarios with passing native coverage")


if __name__ == "__main__":
    main()
