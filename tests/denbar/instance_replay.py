"""@file Compare the approved offline desktop projections with independent native Windows instance tests."""

from collections import Counter
from copy import deepcopy
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys

from instance_contract import ACCESS, BUILD, access, execute, schemas, verified
from instance_interop import require, validate_frames

DESKTOP = ("denbar-service-lab-r1-d1-replay-r1.zip", "8a09cca497d6c017597022c9c25821a6fef00e6e47bd027058b95af15a9801a8", 7)


def schema_check(root, steps):
    """Validate only the draft instance rows against the supplied draft row schema, including deliberate errors."""
    schema = json.loads((root / "three-project-lab.schema.json").read_bytes())
    samples = [{"row": {k: s[k] for k in ("channel", "from", "frame")}, "malformed": s["expect"] == "malformed"}
               for s in steps if s.get("frame", {}).get("type", "").startswith("lab.")]
    script = """
const Ajv = require('ajv/dist/2020');
const {schema, samples} = JSON.parse(require('fs').readFileSync(0, 'utf8'));
const check = new Ajv({strict:false}).compile(schema);
for (const [i, sample] of samples.entries()) {
  if (check(sample.row) === sample.malformed) console.log(i);
}
"""
    result = subprocess.run([os.environ["DENBAR_NATIVE_NODE"], "-e", script], check=True,
                            input=json.dumps({"schema": schema, "samples": samples}).encode(), capture_output=True)
    require(not result.stdout.strip(), "unexpected draft schema decisions at " +
            ",".join(item for item in result.stdout.decode().split() if item.isdecimal())[:100])
    return len(samples)


def two_clicks(replay, instance):
    """Cross-check only the fixture's queue milestones, not a box implementation or its private actions."""
    events = replay("j1-two-clicks", "box")
    first, second = [i for i, event in enumerate(events) if event.get("local") == "pc_cloud_start"]
    require(any(event.get("local") == "page_open" for event in events[:first]), "missing page")
    require(not any(event.get("frame", {}).get("type", "").startswith("session.") for event in events[:first]),
            "session before first click")
    queue = [event["frame"] for event in events[first:second] if "frame" in event]
    require([event["type"] for event in queue] == ["session.start", "session.start.result", "queue.update",
            "session.cancel", "session.cancel.result", "session.resume", "session.resume.result"], "unexpected first click")
    original = queue[1]["payload"]["sessionId"]
    require(all(event["payload"]["sessionId"] == original for event in queue[1:])
            and queue[1]["payload"]["state"] == "QUEUED" and queue[4]["payload"]["state"] == "ENDED"
            and queue[-1]["payload"]["state"] == "ENDED", "queue cancellation not terminal")
    starts = [event["frame"] for event in events[second:] if event.get("frame", {}).get("type") == "session.start.result"]
    prepared = [event["frame"] for event in instance if event.get("frame", {}).get("type") == "cmd.prepare"]
    require(len(starts) == len(prepared) == 1 and starts[0]["payload"]["sessionId"] == prepared[0]["payload"]["sessionId"]
            and starts[0]["payload"]["sessionId"] != original, "second click did not create exactly one new session")


def desktop_cases():
    """Call the approved instance replay once per independent branch and bind to a separate synthetic inventory."""
    with verified(DESKTOP) as root, verified(ACCESS) as published:
        package = runpy.run_path(str(root / "replay_desktop_d1.py"))
        replay = package["replay"]
        paths = {name: replay(name, "instance") for name in package["scenarios"]()}
        steps = [step for path in paths.values() for step in path]
        require(len(paths) == 45 and len(steps) == 681 and len(paths["j1-two-clicks"]) == 35, "unexpected replay size")
        two_clicks(replay, paths["j1-two-clicks"])
        # The approved reference path supplies pre-enrollment to all test cases before consuming their messages.
        reference = {s["step"]: s["frame"]["payload"] for s in paths["desktop"]}
        enrollment = {"boot": reference["W.evidence"]["bootId"], "server": reference["W.evidence"]["certificateSha256"],
                      "client": reference["W.context"]["clientCertificateSha256"], "uuid": reference["W.authorize"]["clientUuid"]}
        require(enrollment["server"] != enrollment["client"] and enrollment["client"] == reference["W.authorize"]["clientCertificateSha256"],
                "missing independent synthetic identities")
        v1 = [s["frame"] for s in steps if "frame" in s and not s["frame"]["type"].startswith("lab.")]
        validate_frames(schemas(published), v1)
        draft = schema_check(root, steps)
        print(f"Projection schema checks passed: {len(v1)} v1, {draft} draft including 3 malformed, 2 local")
        return [{"case": name, "registration": enrollment, "steps": path} for name, path in paths.items()]


def rejected_samples(records):
    """Alter one fact per path independently of the original approved scenarios."""
    base = next(case for case in records if case["case"] == "desktop")
    by_name = {row["step"]: row["frame"]["payload"] for row in base["steps"]}
    subject = by_name["W.context"]
    mutations = [
        ("W.check", "expect", "deny"), ("W.ack", "from", "java"), ("W.online", "frame.re", subject["sessionId"]),
        ("W.evidence", "frame.payload.healthId", subject["bootId"]), ("W.prepare", "frame.ts", 1797897616000),
        ("W.query", "frame.payload.sessionId", subject["leaseId"]), ("W.context", "frame.payload.attemptId", "bad"),
        ("W.context", "frame.payload.sourceIpv4", "192.0.2.31"), ("W.context", "frame.payload.profile", "unknown"),
        ("W.open", "frame.payload.windowExpiresAt", subject["expiresAt"]), ("W.durable", "frame.re", subject["attemptId"]),
        ("W.result", "frame.payload.commandId", subject["sessionId"]), ("W.authorize", "frame.payload.enabled", False),
        ("W.recorded", "frame.payload.phase", "revoked"), ("W.connected", "frame.payload.sessionId", subject["attemptId"]),
        ("W.revoke", "frame.payload.bootId", subject["leaseId"]), ("W.revoked", "frame.payload.oldCertificateDenied", False),
        ("W.recycle", "frame.payload.sessionId", subject["bootId"]), ("W.terminal", "frame.payload.leaseId", subject["attemptId"]),
        ("W.terminal", "frame.payload.clientUuid", None),
    ]
    for step, key, value in mutations:
        sample = deepcopy(base)
        obj = next(row for row in sample["steps"] if row["step"] == step)
        for parent in key.split(".")[:-1]:
            obj = obj[parent]
        field = key.split(".")[-1]
        require(obj[field] != value, "inactive mutation")
        obj[field] = value
        yield sample
    for a, b in [("W.open", "W.result"), ("W.frame", "W.connected"), ("W.recycle", "W.revoke")]:
        sample = deepcopy(base)
        first, second = [next(i for i, row in enumerate(sample["steps"]) if row["step"] == name) for name in (a, b)]
        sample["steps"][first], sample["steps"][second] = sample["steps"][second], sample["steps"][first]
        yield sample


def desktop(binary):
    """Accept only complete per-case native evidence, never the successful exit of a listing command."""
    cases = desktop_cases()
    results = execute(binary, "Offline/DenbarDesktopReplay.MatchesInstanceProjection/*", "DENBAR_R1_DESKTOP", cases)
    report = {}
    for position, (data, result) in enumerate(zip(cases, results)):
        require(result.get("ordinal") == position and result.get("validated") == len(data["steps"]), "partial projection")
        report[data["case"]] = result
    counts = Counter(step.get("from", "local") for case in cases for step in case["steps"])
    properties = report["j1-two-clicks"]
    require(all(properties.get(name) == 1 for name in ("prepare", "windows", "authorized", "revoked", "recycled", "terminal")),
            "incomplete second click")
    mutants = list(rejected_samples(cases))
    rejects = execute(binary, "Offline/DenbarDesktopReplay.RejectsAlteredProjection/*", "DENBAR_R1_MUTANTS", mutants)
    require(all(r.get("rejected") == 1 for r in rejects), "mutated projection accepted")
    print(f"Tamper checks passed: {len(rejects)} altered projections rejected")
    (BUILD / "r1-projection-counts.json").write_text(json.dumps(report, indent=2) + "\n", encoding="ascii")
    print(f"Native desktop projection passed: {len(results)} cases, {sum(counts.values())} steps, "
          f"{counts['peer']} peer, {counts['java']} Java, {counts['local']} local")


def main():
    """Run the offline tests with an explicit, local test_sunshine build."""
    binary = Path(sys.argv[1]).resolve()
    require(binary.name == "test_sunshine.exe" and binary.is_file(), "native tests required")
    access(binary)
    desktop(binary)


if __name__ == "__main__":
    main()
