"""Reads a mechanic recorded with TitanTrainer (.ttr, see plugin/Recording.h). Standard library only, never trusts the file."""
import json
import math
import struct

COLUMNS = [("x", .01), ("y", .01), ("z", .01), ("pitch", 1), ("yaw", 1), ("roll", 1), ("vx", .01), ("vy", .01), ("vz", .01), ("ax", .0001), ("ay", .0001), ("az", .0001)]
COLUMNS += [("ball_" + c, s) for c, s in COLUMNS]
COLUMNS += [(c, .001) for c in ("throttle", "steer", "in_pitch", "in_yaw", "in_roll", "dodge_forward", "dodge_side")] + [("buttons", 1), ("boost", .001), ("state", 1), ("contacts", 1)]
SHARE_SECONDS = 30  # the longest clip that can be shared: also kShareSeconds in plugin/Recording.h
RATE, MAX_FILE, MAX_HEADER = 120, 1 << 20, 16384
MAX_TICKS = SHARE_SECONDS * RATE
TEXTS = ("name", "map", "created", "plugin", "game", "device")
NUMBERS = ("body", "deadzone", "dodge_deadzone", "steering", "air_steering")


class BadFile(ValueError):
    pass


def _varint(data, at):
    value = shift = 0
    while shift < 63:
        if at >= len(data):
            raise BadFile("truncated")
        byte = data[at]
        at += 1
        value |= (byte & 127) << shift
        if byte < 128:
            return value, at
        shift += 7
    raise BadFile("number too long")


def _integer(header, key):
    v = header.get(key)
    if type(v) is not int:
        raise BadFile(key)
    return v


def read_header(data):
    if not 8 <= len(data) <= MAX_FILE or data[:4] != b"TTR1":
        raise BadFile("not a recording")
    size = struct.unpack("<I", data[4:8])[0]
    if size > MAX_HEADER or 8 + size > len(data):
        raise BadFile("header")
    try:
        header = json.loads(data[8:8 + size].decode("utf-8"))
    except (ValueError, RecursionError):
        raise BadFile("header") from None
    if not isinstance(header, dict):
        raise BadFile("header")
    count, first, last = (_integer(header, k) for k in ("count", "from", "to"))
    if _integer(header, "format") != 1 or _integer(header, "rate") != RATE or not 2 <= count <= MAX_TICKS or not 0 <= first < last <= count:
        raise BadFile("length")
    cols = header.get("columns")
    if not isinstance(cols, list) or len(cols) != len(COLUMNS):
        raise BadFile("columns")
    for got, (name, step) in zip(cols, COLUMNS):
        if not isinstance(got, list) or len(got) != 2 or got[0] != name or type(got[1]) not in (int, float) or not step - 1e-6 < got[1] < step + 1e-6:
            raise BadFile("columns")
    for k in TEXTS:
        if not isinstance(header.get(k, ""), str) or len(header.get(k, "")) > 200:
            raise BadFile(k)
    for k in NUMBERS:
        v = header.get(k, 0)
        if type(v) not in (int, float) or not abs(v) <= 1e6:  # also refuses NaN
            raise BadFile(k)
    return header, 8 + size


def read(data):
    """(header, {column: list of raw integers}). Multiply by the column's step for the real value."""
    header, at = read_header(data)
    count, out = header["count"], {}
    for name, _ in COLUMNS:
        if at >= len(data) or data[at] > 2:
            raise BadFile("column " + name)
        order, at = data[at], at + 1
        sums, zeros, values = [0, 0], 0, []
        for i in range(count):
            d = 0
            if zeros:
                zeros -= 1
            else:
                raw, at = _varint(data, at)
                d = (raw >> 1) ^ -(raw & 1)
                if not d:
                    zeros, at = _varint(data, at)
                    if zeros > count - i - 1:
                        raise BadFile("run")
            if abs(d) > 1 << 36:
                raise BadFile("value")
            for o in reversed(range(order)):
                sums[o] += d
                d = sums[o]
            if not -(1 << 31) <= d < 1 << 31:
                raise BadFile("value")
            values.append(d)
        out[name] = values
    if at != len(data):
        raise BadFile("extra bytes")
    return header, out


def real(columns):
    """The same columns in the game's units."""
    steps = dict(COLUMNS)
    return {k: [x * steps[k] for x in v] for k, v in columns.items()}


if __name__ == "__main__":
    import sys
    for path in sys.argv[1:]:
        with open(path, "rb") as f:
            raw = f.read()
        head, cols = read(raw)
        r = real(cols)
        speed = max(math.hypot(a, b) for a, b in zip(r["vx"], r["vy"]))
        print(f"{path}: {head['count'] / RATE:.1f} s, {len(raw) / 1024:.0f} KB, {head['map']}, {head['device']}, top speed {speed:.0f}, {head['name']}")
