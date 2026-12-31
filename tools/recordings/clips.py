"""Studies shared clips on the developer's PC, and makes a lesson of one. Player files are never trusted: see ttr.py.
python clips.py fetch [folder]                          waiting clips of the server, through ssh (TT_SSH=user@host)
python clips.py show <file.ttr>...                      what the player does, and whether the plugin can judge it
python clips.py replay <file.ttr> [times]               the inputs alone, in the game (Free Play and TTLab): do they give the same dashes?
python clips.py lesson <file.ttr> <key> <name> <summary> [drills folder]"""
import csv
import json
import math
import os
import re
import subprocess
import sys

import ttr

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "lab"))
from lab import batch, dash_ticks, jump_ticks, speed_of  # noqa: E402
from record_lessons import build  # noqa: E402

DRILLS = os.path.join(HERE, "..", "..", "drills")
JUMP, HANDBRAKE, BOOST = 1, 2, 4
ON_GROUND, HAS_JUMPED, DOUBLE_JUMPED, DODGING, NEW_CAR = 1, 2, 4, 8, 16
DIRS = ("F", "FR", "R", "BR", "B", "BL", "L", "FL")
BEFORE, AFTER = 20, 70  # ticks kept around a chain


def load(path):
    with open(path, "rb") as f:
        header, raw = ttr.read(f.read())
    return header, ttr.real(raw), raw


def log_of(r, raw, a, b):
    """Ticks a to b as TTLab logs them, moved to where lessons start and heading the same way."""
    deg = lambda name, i: raw[name][i] * 360 / 65536
    turn = 90 - deg("yaw", a)
    c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
    out = []
    for i in range(a, b):
        x, y, vx, vy = r["x"][i] - r["x"][a], r["y"][i] - r["y"][a], r["vx"][i], r["vy"][i]
        state, buttons = raw["state"][i], raw["buttons"][i]
        out.append({"trial": 0, "x": x * c - y * s, "y": x * s + y * c - 3492, "z": r["z"][i], "vx": vx * c - vy * s, "vy": vx * s + vy * c, "vz": r["vz"][i],
                    "pitch": deg("pitch", i), "yaw": (deg("yaw", i) + turn + 180) % 360 - 180, "roll": deg("roll", i),
                    "thr": r["throttle"][i], "steer": r["steer"][i], "ip": r["in_pitch"][i], "iy": r["in_yaw"][i], "ir": r["in_roll"][i],
                    "jump": buttons & JUMP and 1, "boost": buttons & BOOST and 1, "hb": buttons & HANDBRAKE and 1, "contacts": raw["contacts"][i],
                    "onground": state & ON_GROUND and 1, "jumped": state & HAS_JUMPED and 1, "djumped": state & DOUBLE_JUMPED and 1, "dodging": state & DODGING and 1})
    return out


def mirror(log):
    """Lessons lean to the right first: the plugin shows the other side by itself."""
    return [{**t, "yaw": (180 - t["yaw"] + 180) % 360 - 180, **{k: -t[k] for k in ("x", "vx", "roll", "steer", "iy", "ir")}} for t in log]


def direction(t):
    side = t["iy"] if abs(t["iy"]) > abs(t["ir"]) else t["ir"]
    if math.hypot(t["ip"], side) < .3:
        return ""
    return DIRS[round(math.atan2(side, -t["ip"]) / (math.pi / 4)) % 8]


def tries(r, raw):
    """Same rule as Rec::Tries in the plugin: the car or the ball was put somewhere else."""
    out, n = [0], len(r["x"])
    far = lambda p, i: math.dist([r[p + k][i] for k in "xyz"], [r[p + k][i - 1] for k in "xyz"]) > 200
    for i in range(1, n):
        if raw["state"][i] & NEW_CAR or far("", i) or far("ball_", i):
            if i - out[-1] < 60:
                out[-1] = i
            else:
                out.append(i)
    return list(zip(out, out[1:] + [n]))


def events(log, r, a):
    """[(tick, kind, text)] of one try."""
    out = [(i, "jump", "jump") for i in jump_ticks(log)]
    for i in dash_ticks(log):
        # A dodge gives its speed over a few ticks. The stick counts on the tick before: the one the game used.
        d, before = direction(log[i - 1]) or direction(log[i]), log[i - 1]
        gain = max(speed_of(t) for t in log[i:i + 9]) - speed_of(before)
        ground = before["contacts"] >= 1 and before["z"] < 60
        kind = "dash" if ground and d else "dodge" if d else "double jump"
        out.append((i, kind, f"{kind} {d}".strip() + f", {gain:+.0f} uu/s, {before['contacts']} wheels down, height {before['z']:.0f}, roll {before['roll']:.0f}"))
    last = -99
    for i in range(1, len(log)):
        k = a + i
        kick = math.dist([r["ball_v" + c][k] for c in "xyz"], [r["ball_v" + c][k - 1] for c in "xyz"])
        if kick > 60 and i - last > 12 and math.dist([r[c][k] for c in "xyz"], [r["ball_" + c][k] for c in "xyz"]) < 260:
            out.append((i, "touch", f"ball touched, now at {math.hypot(*(r['ball_v' + c][k] for c in 'xyz')):.0f} uu/s, height {r['ball_z'][k]:.0f}"))
            last = i
        if log[i]["z"] > 150 and log[i]["contacts"] >= 3 > log[i - 1]["contacts"] and abs(log[i]["z"]) < 1900 and math.dist([r[c][k] for c in "xyz"], [r["ball_" + c][k] for c in "xyz"]) < 200:
            out.append((i, "reset", "flip reset on the ball"))
    return sorted(out)


def chain_of(log):
    """(first tick, end, [directions]) of the longest run of ground dashes after one jump, or None."""
    best = None
    jumps, hits = jump_ticks(log), dash_ticks(log)
    for n, j in enumerate(jumps):
        until = jumps[n + 1] if n + 1 < len(jumps) else len(log)
        run = []
        for h in (h for h in hits if j < h < until):
            if not (log[h - 1]["contacts"] >= 1 and log[h - 1]["z"] < 60 and direction(log[h - 1])):
                break
            run.append(h)
        if run and (best is None or len(run) > len(best[2])):
            best = max(0, j - BEFORE), min(until, run[-1] + AFTER), [direction(log[h - 1]) for h in run]
    return best


def other_side(d):
    return d.translate(str.maketrans("LR", "RL"))


def chain_log(path, wanted=None):
    """The best chain of a clip, leaning right, ready to be a lesson: (log, directions)."""
    _, r, raw = load(path)
    found = []
    for a, b in tries(r, raw):
        got = chain_of(log_of(r, raw, a, b))
        if got:
            found.append((len(got[2]), a + got[0], a + got[1], got[2]))
    if not found:
        return None, []
    _, a, b, dirs = max(found, key=lambda f: f[0])
    log = log_of(r, raw, a, b)
    if log[dash_ticks(log)[0] - 1]["roll"] < 0:
        log, dirs = mirror(log), [other_side(d) for d in dirs]
    return log, dirs


def turned(log):
    """Degrees the nose turned to the left between the first dash and the last."""
    hits = dash_ticks(log)
    return -sum((b["yaw"] - a["yaw"] + 180) % 360 - 180 for a, b in zip(log[hits[0]:hits[-1]], log[hits[0] + 1:]))


def asked(log):
    """What a lesson made of it asks. Measured in the game: the straight chain drifts by 28 degrees, Titan's turn makes 55 and asks 40."""
    return int(turned(log) * .75 // 5 * 5) if turned(log) >= 40 else 0


def lessons():
    for name in sorted(os.listdir(DRILLS)):
        if name.endswith(".json"):
            with open(os.path.join(DRILLS, name), encoding="utf-8") as f:
                d = json.load(f)
            if d["kind"] == "lesson":
                yield d["name"], [s["dir"] for s in d["steps"] if s["action"] == "dash"], d.get("turn", 0)


def judge(logs, dirs, turn=0):
    """The plugin's own coach, if tools/lab/coach_test.cpp was compiled (TT_COACH=path of the exe)."""
    exe = os.environ.get("TT_COACH")
    if not exe:
        return "not judged: set TT_COACH"
    path = os.path.join(os.path.dirname(os.path.abspath(exe)), "clip.csv")
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, list(logs[0][0]))
        w.writeheader()
        for n, log in enumerate(logs):
            w.writerows({**t, "trial": n} for t in log)
    return subprocess.run([exe, path, ",".join(dirs), str(turn)], capture_output=True, text=True, check=True).stdout.strip()


def show(path):
    header, r, raw = load(path)
    plain = lambda t: "".join(c for c in str(t) if c.isprintable())
    print(f"\n{os.path.basename(path)}  {plain(header.get('name', ''))}  {header['count'] / ttr.RATE:.1f} s, {plain(header.get('map', ''))}, {plain(header.get('device', ''))}, top speed {max(map(math.hypot, r['vx'], r['vy'])):.0f}")
    kinds = set()
    for n, (a, b) in enumerate(tries(r, raw), 1):
        log = log_of(r, raw, a, b)
        got = events(log, r, a)
        kinds |= {k for _, k, _ in got}
        print(f" try {n}, from {a / ttr.RATE:.2f} s")
        for i, _, text in got:
            print(f"  {(a + i) / ttr.RATE:7.2f}  {text}")
    log, dirs = chain_log(path)
    if not log:
        print(" No ground dash: the plugin has no judge for this one yet." if kinds else " Nothing happens in it.")
        return
    turn = asked(log)
    print(f" Longest chain: {' '.join(dirs)} (leaning right first), turning {turned(log):.0f} degrees left")
    same = [name for name, d, t in lessons() if d == dirs and bool(t) == bool(turn)]
    print(f" {'Already taught by: ' + ', '.join(same) if same else 'No lesson has this chain.'}")
    print(" Coach:", judge([log], dirs, turn))
    if kinds & {"touch", "reset", "dodge"}:
        print(" The rest (ball, dodges in the air) has no judge yet.")


def script(log):
    """The player's inputs as TTLab rows, one per run of equal ticks."""
    rows = []
    for t in log:
        row = [round(t[k], 3) for k in ("thr", "steer", "ip", "iy", "ir")] + [t["jump"], t["boost"], t["hb"]]
        if rows and rows[-1][1:] == row:
            rows[-1][0] += 1
        else:
            rows.append([1, *row])
    return rows


def replay(path, times=1):
    log, dirs = chain_log(path)
    if not log:
        return "no ground dash to replay"
    t = log[0]
    start = (0, -3500, 17, 0, round(speed_of(t)), 0, 90, .33)
    logs = batch([script(log)] * times, start=start)
    same = [[direction(x[i - 1]) for i in dash_ticks(x)] == dirs for x in logs]
    off = [math.dist([x[-1][k] - x[0][k] for k in "xy"], [log[len(x) - 1 if len(x) <= len(log) else -1][k] - log[0][k] for k in "xy"]) for x in logs]
    print(f"{sum(same)}/{times} give the same dashes ({' '.join(dirs)}), {max(off):.0f} units away at the end")
    print(judge(logs, dirs, asked(log)))
    return None if all(same) else "the inputs alone do not give the same dashes"


def lesson(path, key, name, summary, folder=DRILLS):
    if not re.fullmatch(r"[a-z0-9_]{3,60}", key):
        return "the key: small letters, digits and _"
    log, dirs = chain_log(path)
    if not log:
        return "no ground dash in this clip: it cannot be a lesson yet"
    if any(d not in ("F", "FL", "FR", "L", "R") for d in dirs):
        return "a dash backwards: no words for it yet"
    out = os.path.join(folder, key + ".json")
    if os.path.exists(out):
        return out + " exists already"
    d = build(key, name, [(x, 0) for x in dirs], summary, log, asked(log))
    d = {**{k: v for k, v in d.items() if k not in ("steps", "frames")}, "source_replay": "shared by a player", "community": "yes", "steps": d["steps"], "frames": d["frames"]}
    text = json.dumps(d, separators=(",", ":"), ensure_ascii=False)
    with open(out, "w", encoding="utf-8") as f:
        f.write(text.replace("],[", "],\n[").replace('"steps"', '\n"steps"').replace('"frames"', '\n"frames"'))
    print(f"{out}: {' '.join(dirs)}, {len(d['frames'])} ticks. Next: try it in the game, then `admin lesson {key} <clip ids>`.")


def fetch(folder=os.path.join(HERE, "..", "..", "dist", "clips")):
    host = os.environ.get("TT_SSH")
    if not host:
        return "set TT_SSH to user@host"
    def remote(command):
        return subprocess.run(["ssh", *os.environ.get("TT_SSH_OPTIONS", "").split(), host, "docker exec titantrainer-api " + command], capture_output=True, check=True).stdout
    os.makedirs(folder, exist_ok=True)
    ids = [line.split()[0].decode("ascii", "replace") for line in remote("python -m admin list waiting").splitlines() if line.strip()]
    for id in ids:
        path = os.path.join(folder, id + ".ttr")
        if not re.fullmatch(r"[0-9a-f]{16}", id) or os.path.exists(path):
            continue
        card = remote("python -m admin show " + id).decode("utf-8", "replace")
        file = re.search(r"^file: +(/[\w./-]+)$", card, re.M)
        if not file:
            print(id, "has no file")
            continue
        data = remote("cat " + file[1])
        try:
            ttr.read(data)
        except ttr.BadFile as e:
            print(id, "refused:", e)
            continue
        with open(path, "wb") as f:
            f.write(data)
        with open(path[:-4] + ".txt", "w", encoding="utf-8") as f:
            f.write(card)
        print("fetched", id)
    print(len(ids), "waiting on the server")


def main(args):
    command, rest = (args[0], args[1:]) if args else ("", [])
    if command == "show" and rest:
        ttr.MAX_TICKS, ttr.MAX_FILE = 3600 * ttr.RATE, 32 << 20  # also the player's own long recordings
        for path in rest:
            try:
                show(path)
            except ttr.BadFile as e:
                print(os.path.basename(path), "refused:", e)
    elif command == "replay" and 1 <= len(rest) <= 2:
        return replay(rest[0], int(rest[1]) if len(rest) > 1 else 1)
    elif command == "lesson" and 4 <= len(rest) <= 5:
        return lesson(*rest)
    elif command == "fetch" and len(rest) <= 1:
        return fetch(*rest)
    else:
        return __doc__


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="replace")
    try:
        sys.exit(main(sys.argv[1:]))
    except ttr.BadFile as e:
        sys.exit(f"not a usable clip: {e}")
