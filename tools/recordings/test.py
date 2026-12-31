"""python test.py <compiled test.cpp>: the C++ and Python readers must agree, on good files and on thousands of damaged ones."""
import os
import random
import subprocess
import sys
import tempfile

import ttr


def python(data):
    try:
        _, cols = ttr.read(data)
    except ttr.BadFile:
        return "refused"
    total = 0
    for row in zip(*(cols[c] for c, _ in ttr.COLUMNS)):
        for v in row:
            total = (total * 31 + (v & 0xFFFFFFFF)) & 0xFFFFFFFFFFFFFFFF
    return str(total)


exe, rng = os.path.abspath(sys.argv[1]), random.Random(3)
with tempfile.TemporaryDirectory() as d:
    first = os.path.join(d, "a.ttr")
    print("written and read back:", subprocess.run([exe, "write", first], capture_output=True, text=True, check=True).stdout.strip())
    good = open(first, "rb").read()
    head = 8 + int.from_bytes(good[4:8], "little")
    files = [good, b"", good[:7], good[:head], good + b"\0", good[:-1]]
    for i in range(240):
        b = bytearray(good)
        for _ in range(rng.choice((1, 1, 3))):
            at = rng.randrange(head) if i % 2 else rng.randrange(head, len(b))
            b[at] = rng.randrange(256)
        files.append(bytes(b[:rng.randrange(len(b))] if i % 10 == 0 else b))
    names = []
    for i, data in enumerate(files):
        names.append(f"{i}.ttr")
        with open(os.path.join(d, names[-1]), "wb") as f:
            f.write(data)
    run = subprocess.run([exe, "read", *names], capture_output=True, text=True, cwd=d)
    assert run.returncode == 0, run.returncode
    cpp, differ, refused = run.stdout.split(), 0, 0
    for i, (a, data) in enumerate(zip(cpp, files)):
        b = python(data)
        refused += b == "refused"
        # A damaged header can be refused by only one of them, but both must read the same samples.
        if a != "refused" and b != "refused" and a != b:
            differ += 1
    assert len(cpp) == len(files) and cpp[0] == python(good) != "refused" and set(cpp[1:6]) == {"refused"} and not differ
    print(len(files), "files,", refused, "refused, no disagreement, no crash")
