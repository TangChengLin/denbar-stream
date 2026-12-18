"""@file Check that malformed or contradictory GoogleTest evidence cannot enter the J1 handoff."""

import argparse
import copy
import hashlib
import io
import json
from pathlib import Path
import xml.etree.ElementTree as xml
import zipfile

from j1_samples import check, peer_bundle, transport_evidence


def verify(path):
    """Mutate an actual passing transport record in memory, without saving raw test data."""
    baseline = transport_evidence(path)
    document = xml.parse(path).getroot()
    case = "./testsuite[@name='DenbarPairingWindowWire']/testcase[@name='InstanceReplayAcrossRestartOpensOneRealWindowThenDeniesOldClient']"
    evidence = "./properties/property[@name='j1Evidence']"
    failures = []
    count = 0

    def rejected(label, edit):
        """Require one invalid document to be rejected by the public export path."""
        nonlocal count
        count += 1
        root = copy.deepcopy(document)
        test = root.find(case)
        prop = test.find(evidence)
        edit(root, test, prop)
        try:
            transport_evidence(io.BytesIO(xml.tostring(root)))
        except ValueError:
            return
        failures.append(label)

    rejected("failed run", lambda root, t, p: root.set("failures", "1"))
    rejected("run error", lambda root, t, p: root.set("errors", "1"))
    rejected("skipped", lambda r, t, p: xml.SubElement(t, "skipped"))
    rejected("case error", lambda r, t, p: xml.SubElement(t, "error"))
    rejected("case failure", lambda r, t, p: xml.SubElement(t, "failure"))
    rejected("incomplete", lambda r, t, p: t.set("result", "suppressed"))
    rejected("not run", lambda r, t, p: t.set("status", "notrun"))
    rejected("missing evidence", lambda r, t, p: t.remove(t.find("properties")))
    rejected("duplicate evidence", lambda r, t, p: t.find("properties").append(copy.deepcopy(p)))
    rejected("ambiguous keys", lambda r, t, p: p.set("value", '{"windowPosts":2,' + p.get("value")[1:]))
    rejected("ambiguous event", lambda r, t, p: p.set("value", p.get("value").replace('"kind":', '"kind":"invalid","kind":', 1)))
    for field, value in (
        ("extra", "unlisted"),
        ("windowPosts", 2),
        ("authorizations", 0),
        ("oldApplistXmlStatus", 200),
        ("oldServerinfoXmlStatus", 200),
        ("clientsAfter", 1),
        ("inputsIdleAfter", 1),
        ("streamsAfter", 1),
        ("appIdAfter", "7608024"),
        ("available", True),
        ("encoderConfiguration", {"measured": True}),
        ("runId", "invalid"),
        ("runId", None),
        ("events", None),
        ("events", [None, None]),
        ("events", [{}, {}]),
        ("events", list(reversed(baseline["events"]))),
        ("events", [baseline["events"][0], {**baseline["events"][1], "utcMs": 1}]),
    ):
        rejected(field, lambda r, t, p: p.set("value", json.dumps({**baseline, field: value})))
    check(not failures, "false positives: " + ", ".join(failures))
    print(f"J1 export checks passed: 1 original and {count} rejected mutations")


def verify_bundle(path):
    """Require all scenarios in a single passing XML and prohibit local files in the peer bundle."""
    document = xml.parse(path).getroot()
    document.set("private", "marker-from-raw-report")
    destination = io.BytesIO()
    peer_bundle(io.BytesIO(xml.tostring(document)), destination)
    with zipfile.ZipFile(destination) as archive:
        names = sorted(archive.namelist())
        check(names == sorted(("README.md", "applist.xml", "cases.tsv", "desktop-audit.example.json", "j1-loopback.json",
                               "launch.xml", "media-registration.example.json", "serverinfo.xml", "SHA256SUMS")), "bundle file list")
        checksums = ""
        for name in names:
            if name != "SHA256SUMS":
                data = archive.read(name)
                check(b"marker-from-raw-report" not in data and b"managementSha256" not in data, "unsafe export")
                checksums += f"{hashlib.sha256(data).hexdigest()}  {name}\n"
        check(checksums.encode() == archive.read("SHA256SUMS"), "bundle checksums")
        check(json.loads(archive.read("j1-loopback.json")) == transport_evidence(path), "incorrect evidence")
    for mutation in ("duplicate", "skipped", "missing", "failed"):
        bad = copy.deepcopy(document)
        suite = bad.find("./testsuite[@name='DenbarInstanceLease']")
        test = suite.find("./testcase[@name='WrongCertificateNeverProducesAuthorizationOrMediaEvents']")
        if mutation == "duplicate":
            suite.append(copy.deepcopy(test))
        elif mutation == "missing":
            suite.remove(test)
        else:
            xml.SubElement(test, "skipped" if mutation == "skipped" else "failure")
        destination = io.BytesIO()
        try:
            peer_bundle(io.BytesIO(xml.tostring(bad)), destination)
        except ValueError:
            check(not destination.getvalue(), "partial bundle")
        else:
            raise ValueError("invalid scenario accepted")
    print("J1 peer bundle checks passed: allowlist, checksums, private XML excluded, 4 rejected scenario mutations")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("report", type=Path)
    parser.add_argument("--full", action="store_true", help="also check bundle creation using a full suite report")
    options = parser.parse_args()
    verify(options.report)
    if options.full:
        verify_bundle(options.report)
