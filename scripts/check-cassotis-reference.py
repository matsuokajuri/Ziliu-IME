#!/usr/bin/env python3
"""Smoke-test the official portable Cassotis engine without installing an IME."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

FRAME = struct.Struct("<4sHHHHIQQQI")
RESULT = struct.Struct("<HHBHBiiiI")
KEY = struct.Struct("<HHHHIIIQ")
U32 = struct.Struct("<I")
CANDIDATE = struct.Struct("<BBBBiiiI")
DICTIONARIES = {
    "dict_sc.db": "f7c599f92282034d3d4af95ca27e6dbb9e5708d0265471a8d273c335a4faa904",
    "dict_tc.db": "e1263f9d3810c2b53b5eb710ce15de8170b1b2a43be1dfc8a0fce0d4d115dac9",
}
CASES = ("nihao", "nh", "nih", "jintiantianqizhenhao")


def receive(sock, size):
    result = bytearray()
    while len(result) < size:
        data = sock.recv(size - len(result))
        if not data:
            raise ConnectionError("Cassotis closed the socket")
        result.extend(data)
    return bytes(result)


class Client:
    def __init__(self, sock):
        self.sock = sock
        self.request = 0

    def send(self, action, payload=b"", *, reply=None, context=1, generation=1):
        self.request += 1
        self.sock.sendall(
            FRAME.pack(b"CSIM", 1, 0, action, 0, 0, self.request, context,
                       generation, len(payload)) + payload
        )
        magic, major, minor, kind, reserved, flags, request, ctx, gen, size = (
            FRAME.unpack(receive(self.sock, FRAME.size))
        )
        if (magic, major, minor, reserved, request, ctx, gen) != (
            b"CSIM", 1, 0, 0, self.request, context, generation
        ) or size > (1 << 20):
            raise ValueError("Invalid frame from Cassotis")
        body = receive(self.sock, size)
        if flags != 1 or kind != (action if reply is None else reply):
            raise ValueError(f"Cassotis rejected request {action}, kind={kind}, flags={flags}: {body[:100]!r}")
        return body

    def key(self, generation, letter="", special=0):
        data = letter.encode("utf-8")
        payload = KEY.pack(1, 0, special, 0, 0, 0, 0, time.monotonic_ns() // 1_000_000)
        return decode_result(self.send(10, payload + U32.pack(len(data)) + data,
                                       reply=11, generation=generation))


def decode_result(data):
    schema, header_reserved, handled, reserved, flags, selected, page, pages, code = RESULT.unpack_from(data)
    if schema != 2 or header_reserved or reserved or flags & ~31 or handled not in (0, 1):
        raise ValueError(f"Unsupported Cassotis result: schema={schema}, flags={flags}, status={code}")
    pos = RESULT.size

    def take_string():
        nonlocal pos
        size, = U32.unpack_from(data, pos)
        pos += U32.size
        if size > len(data) - pos:
            raise ValueError("Truncated Cassotis text")
        value = data[pos:pos + size].decode("utf-8", "strict")
        pos += size
        return value

    commit, preedit, query, completion, error = (take_string() for _ in range(5))
    count, = U32.unpack_from(data, pos)
    pos += U32.size
    if count > 256:
        raise ValueError("Oversized Cassotis candidate list")
    candidates = []
    for _ in range(count):
        source, display, has_weight, deletable, score, _, _, _ = CANDIDATE.unpack_from(data, pos)
        pos += CANDIDATE.size
        if source > 2 or display > 2 or has_weight > 1 or deletable > 1:
            raise ValueError("Invalid Cassotis candidate")
        candidates.append((take_string(), take_string(), score))
    raw = take_string()
    if pos != len(data) or error or code:
        raise ValueError(f"Cassotis result status {code}: {error!r}")
    return {"commit": commit, "preedit": preedit, "query": query,
            "completion": completion, "raw": raw, "flags": flags,
            "selected": selected, "page": page, "pages": pages,
            "handled": bool(handled), "candidates": candidates}


def wait_until(server, predicate, timeout, log):
    deadline = time.monotonic() + timeout
    while server.poll() is None and time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.05)
    raise RuntimeError(f"Cassotis not ready ({server.poll()}): {log.read_text(errors='replace')[-2000:]}")


def check_release(root):
    share = root / "usr/share/cassotis-ime"
    binary_dir = root / "usr/libexec/cassotis-ime"
    for name, expected in DICTIONARIES.items():
        with (share / name).open("rb") as db:
            if hashlib.file_digest(db, "sha256").hexdigest() != expected:
                raise ValueError(f"{name} does not match official 2.8.0")
    return share, binary_dir


def smoke(root, artifact):
    share, binary_dir = check_release(root)
    cpus = sorted(os.sched_getaffinity(0))[:2]
    if len(cpus) != 2:
        raise RuntimeError("Two local CPU threads must be available")
    with tempfile.TemporaryDirectory(prefix="ziliu-cassotis-") as folder:
        temp = Path(folder)
        env = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8",
               "HOME": str(temp), "XDG_CACHE_HOME": str(temp / "cache"),
               "XDG_RUNTIME_DIR": str(temp / "run"), "XDG_DATA_HOME": str(temp / "data"),
               "XDG_CONFIG_HOME": str(temp / "config"), "LD_LIBRARY_PATH": str(binary_dir)}
        (temp / "run").mkdir(mode=0o700)
        sock_path = temp / "run/engine.sock"
        log = temp / "engine.log"
        binary = binary_dir / "cassotis-engine"
        version = subprocess.check_output([binary, "--version"], env=env, text=True, timeout=5).strip()
        if version != "2.8.0":
            raise ValueError(f"Unexpected Cassotis executable version: {version!r}")
        args = ["prlimit", "--as=4294967296", "--", "taskset", "-c", ",".join(map(str, cpus)),
                str(binary), "--serve", "--dictionary", str(share / "dict_sc.db"),
                "--dictionary-traditional", str(share / "dict_tc.db"),
                "--user-dictionary", "", "--socket", str(sock_path)]
        with log.open("wb") as stream:
            server = subprocess.Popen(args, stdin=subprocess.DEVNULL,
                                      stdout=stream, stderr=subprocess.STDOUT,
                                      env=env, start_new_session=True, umask=0o077)
        try:
            wait_until(server, sock_path.is_socket, 20, log)
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                sock.settimeout(2)
                sock.connect(str(sock_path))
                client = Client(sock)
                if client.send(3, b"ziliu", reply=4, context=0, generation=0) != b"ziliu":
                    raise ValueError("Cassotis ping mismatch")
                client.send(5, generation=0)
                client.send(8, struct.pack("<HHB", 1, 0, 1))
                for letter in CASES[-1]:
                    client.key(1, letter)
                client.send(6, generation=1)
                wait_until(server,
                           lambda: all(marker in log.read_text(errors="replace") for marker in (
                               "shared character LM loaded in host process threads=2",
                               "shared character LM correction loaded in host process")),
                           90, log)
                rows = {}
                for sample in CASES:
                    generation = 1
                    client.send(5, generation=0)
                    client.send(8, struct.pack("<HHB", 1, 0, 1))
                    spans = []
                    for letter in sample:
                        begin = time.perf_counter_ns()
                        result = client.key(generation, letter)
                        spans.append(round((time.perf_counter_ns() - begin) / 1e6, 3))
                    if not result["handled"] or not result["candidates"]:
                        raise ValueError(f"No candidates for {sample}")
                    commit = client.key(generation, special=5)["commit"]
                    if not commit:
                        raise ValueError(f"No commit for {sample}")
                    rows[sample] = {"top": [x[0] for x in result["candidates"][:5]],
                                    "commit": commit, "ipc_key_ms": spans}
                    client.send(6, generation=generation)
                if "你好" not in rows["nihao"]["top"]:
                    raise ValueError("Expected greeting absent")
                client.send(14, context=0, generation=0)
            if server.wait(timeout=10) != 0:
                raise RuntimeError("Cassotis did not shut down cleanly")
            evidence = {"backend": "Cassotis Linux 2.8.0 (local reference, not Ziliu)",
                        "lm_threads": 2, "cases": rows, "engine_log": log.read_text(errors="replace")}
            result_json = json.dumps(evidence, ensure_ascii=False, indent=2)
            if artifact:
                with artifact.open("x", encoding="utf-8") as output:
                    output.write(result_json + "\n")
            print(result_json)
        finally:
            if server.poll() is None:
                server.terminate()
                try:
                    server.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait(timeout=5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="root/ inside the verified official portable archive")
    parser.add_argument("--artifact", type=Path)
    args = parser.parse_args()
    smoke(args.root.resolve(strict=True), args.artifact)


if __name__ == "__main__":
    main()
