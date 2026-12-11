#!/usr/bin/env python3
"""Compare native Windows Cassotis with a local upstream 2.8.0 reference."""
import argparse
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile
import time

REFERENCE = runpy.run_path(str(Path(__file__).with_name("check-cassotis-reference.py")))
Client = REFERENCE["Client"]
CASES = REFERENCE["CASES"]


class Duplex:
    """The same reader supports the upstream socket and the native raw stdio."""
    def __init__(self, child):
        self.reader = child.stdout
        self.writer = child.stdin

    def recv(self, size):
        return self.reader.read(size)

    def sendall(self, data):
        self.writer.write(data)
        self.writer.flush()


def probe(exe, reference):
    runtime = exe.parent
    for name in ("dict_sc.db", "dict_tc.db"):
        if not (runtime / name).is_file():
            raise RuntimeError(f"Missing native runtime asset: {name}")

    # Empty user database: keep production settings and learned words untouched.
    args = [str(exe), "--stdio", "--dictionary", str(runtime / "dict_sc.db"),
            "--dictionary-traditional", str(runtime / "dict_tc.db"),
            "--user-dictionary", ""]
    cases = {}
    with tempfile.TemporaryFile(mode="w+b") as log:
        with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                              cwd=runtime, creationflags=subprocess.CREATE_NO_WINDOW) as child:
            try:
                client = Client(Duplex(child))
                if client.send(3, b"native-parity", reply=4, context=0, generation=0) != b"native-parity":
                    raise RuntimeError("Native IPC readiness failed")
                # Match the reference warm-up so cache state does not differ
                # before comparing the timed candidates. Discard the context.
                client.send(5, generation=0)
                client.send(8, struct.pack("<HHB", 1, 0, 1))
                for letter in CASES[-1]:
                    client.key(1, letter)
                client.send(6)
                for sample in CASES:
                    client.send(5, generation=0)
                    client.send(8, struct.pack("<HHB", 1, 0, 1))
                    key_latencies = []
                    for letter in sample:
                        start = time.perf_counter_ns()
                        result = client.key(1, letter)
                        key_latencies.append(round((time.perf_counter_ns() - start) / 1e6, 3))
                    top = [candidate[0] for candidate in result["candidates"][:5]]
                    commit = client.key(1, special=5)["commit"]
                    expected = reference["cases"][sample]
                    cases[sample] = {"top": top, "commit": commit, "ipc_key_ms": key_latencies,
                                     "exact_match": top == expected["top"] and commit == expected["commit"]}
                    client.send(6)
                client.send(14, context=0, generation=0)
                if child.wait(timeout=10):
                    raise RuntimeError("Native host did not shut down cleanly")
            finally:
                if child.poll() is None:
                    child.terminate()
                    child.wait(timeout=5)
                log.seek(0)
                detail = log.read(32768).decode("utf-8", errors="replace")
                if detail:
                    print(detail, end="")
    if "shared character LM loaded in host process threads=2" not in detail:
        raise RuntimeError("No proof that native two-thread model initialized")
    if "shared character LM correction loaded in host process" not in detail:
        raise RuntimeError("No proof that native correction model initialized")
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path, help="ZiliuCassotisHost.exe in its prepared runtime bundle")
    parser.add_argument("reference", type=Path, help="JSON from check-cassotis-reference.py --artifact")
    parser.add_argument("--artifact", type=Path)
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("The native host must be exercised directly on Windows")
    reference = json.loads(args.reference.read_text(encoding="utf-8"))
    if reference["backend"] != "Cassotis Linux 2.8.0 (local reference, not Ziliu)" or reference["lm_threads"] != 2:
        parser.error("Expected the official v2.8.0 two-thread reference report")
    result = probe(args.exe.resolve(strict=True), reference)
    report = json.dumps({"cases": result, "exact_match": all(x["exact_match"] for x in result.values())},
                        ensure_ascii=False, indent=2)
    print(report)
    if args.artifact:
        with args.artifact.open("x", encoding="utf-8") as out:
            out.write(report + "\n")
    if not all(row["exact_match"] for row in result.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
