"""@file Verify the approved offline archives before passing examples to the native instance tests."""

from contextlib import contextmanager
from hashlib import sha256
from io import BytesIO
import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile
from xml.etree import ElementTree
from zipfile import ZipFile

from instance_interop import require, validate_frames

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "cmake-build-workflow"
ACCESS = ("denbar-service-instance-access-r1.zip", "d634502871cf3b56c2fcac4006a4cb1144b006d6b68e81ade72dfd1f77f3fd3c", 44)



@contextmanager
def verified(package):
    """Authenticate the original bytes, independently extract and verify the complete manifest before execution."""
    name, digest, count = package
    original = (ROOT / name).read_bytes()
    require(sha256(original).hexdigest() == digest, "unapproved package")
    BUILD.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="offline-", dir=BUILD) as directory, ZipFile(BytesIO(original)) as archive:
        root = Path(directory)
        names = archive.namelist()
        require(len(names) == count + 1 and len(set(path.casefold() for path in names)) == len(names), "ambiguous archive")
        for path in names:
            require(re.fullmatch(r"[\w./-]+", path) and ".." not in path.split("/")
                    and (root / path).resolve().is_relative_to(root.resolve()), "unsafe archive path")
            target = root / path
            target.parent.mkdir(exist_ok=True, parents=True)
            with target.open("xb") as output:
                output.write(archive.read(path))
        manifest = (root / "SHA256SUMS").read_bytes()
        entries = [line.split("  ", 1) for line in manifest.decode().splitlines()]
        require(sorted(path for _, path in entries) == sorted(set(names) - {"SHA256SUMS"}), "incomplete manifest")
        for expected, path in entries:
            require(sha256((root / path).read_bytes()).hexdigest() == expected, "manifest mismatch")
        print(f"{name} SHA-256 OK, {len(entries)} entries, SHA256SUMS {sha256(manifest).hexdigest()}")
        yield root


def schemas(root):
    """Read the original published schemas from a verified instance-access package."""
    values = {p.name.removesuffix(".schema.json"): json.loads(p.read_bytes())
              for p in (root / "schema/instance").glob("*.schema.json")}
    require(len(values) == 18, "missing schema")
    return values


def execute(binary, test_name, flag, items):
    """Send newline-delimited JSON through an inherited pipe only, collecting allowlisted numeric properties."""
    with tempfile.TemporaryDirectory(prefix="native-", dir=BUILD) as directory:
        xml = Path(directory) / "out.xml"
        profile = BUILD / ("r1-replay-gcov-" + sha256(binary.read_bytes()).hexdigest()[:16])
        payload = b"".join(json.dumps(row, separators=(",", ":")).encode("ascii") + b"\n" for row in items)
        result = subprocess.run([binary, "--gtest_filter=" + test_name, "--gtest_shuffle=0", "--gtest_output=xml:" + str(xml)],
                                cwd=binary.parent, input=payload, capture_output=True, timeout=180,
                                env={**os.environ, "GCOV_PREFIX": str(profile), flag: str(len(items))})
        require(b"libgcov profiling error" not in result.stderr, "incompatible coverage profile")
        require(xml.is_file(), "native test did not produce a report")
        cases = ElementTree.parse(xml).findall(".//testcase")
        require(len(cases) == (1 if flag == "DENBAR_R1_CODEC" else len(items)), "native test not executed")
        for index, case in enumerate(cases):
            for failure in case.findall("failure"):
                diagnostic = re.search(r"(?:ordinal|step) \d+(?: at check \d+)?", failure.get("message", ""))
                print("Rejected offline case", index + 1, diagnostic.group() if diagnostic else "native assertion")
        require(not result.returncode and all(case.get("result") == "completed" and case.find("failure") is None
                                              for case in cases), "native verification failed")
        return [{item.get("name"): int(item.get("value")) for item in case.findall("properties/property")
                 if item.get("value", "").isdecimal()} for case in cases]


def access(binary):
    """Call frames exactly once, then use both AJV and the transport's actual incoming and outgoing codecs."""
    with verified(ACCESS) as root:
        examples = list(runpy.run_path(str(root / "check_instance_access.py"))["frames"]().values())
        require(len(examples) == 22, "missing example")
        validate_frames(schemas(root), examples)
        result = execute(binary, "DenbarInstanceProtocol.PublishedInstanceAccessR1", "DENBAR_R1_CODEC", examples)
        require(result[0].get("validated") == len(examples), "partial codec run")
        print("Native codec and AJV passed: 18 schemas, 22 independent examples, 14 inbound, 8 outbound")


def main():
    """Run the offline tests with an explicit, local test_sunshine build."""
    binary = Path(sys.argv[1]).resolve()
    require(binary.name == "test_sunshine.exe" and binary.is_file(), "native tests required")
    access(binary)


if __name__ == "__main__":
    main()
