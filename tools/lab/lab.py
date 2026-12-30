"""Client for the TTLab dev plugin: runs input scripts through Rocket League's real physics (Free Play only)."""
import csv
import math
import os
import time

LAB = os.path.join(os.environ["APPDATA"], "bakkesmod/bakkesmod/data/TitanTrainer/lab")
START = (0, -3500, 17, 0, 1000, 0, 90, 0.33)
STICK = {"F": (1, 0), "FL": (1, -1), "FR": (1, 1), "L": (0, -1), "R": (0, 1), "BL": (-1, -1), "BR": (-1, 1), "B": (-1, 0)}


def row(ticks, throttle=1, fwd=0, side=0, roll=0, jump=0, boost=0, slide=0):
    """ticks < 0 waits for wheel contact (max |ticks|); < -2000 waits until a dodge is available without jumping."""
    return (ticks, throttle, side, -fwd, side, roll, jump, boost, slide)


def roll_wait(deg, above=False):
    """ticks value for row(): wait until a dodge is ready and the roll is <= deg (or >= deg), like a player watching the card."""
    return -(3300 if above else 3000) - (100 + round(deg))


def chain(dashes, lean=10, tail=(12, 60), side=1):
    """Hop, lean (air roll), release, then dash with powerslide held from the first dash on
    (measured: sliding on the first wheel contact shrinks the next window from 13+ ticks to about 6). dashes: [(direction, extra ticks to wait once the dodge is ready)]."""
    rows = [row(20), row(3, jump=1), row(1, slide=1), row(lean, roll=side, slide=1), row(-170)]
    for i, (d, delay) in enumerate(dashes):
        if i:
            rows += [row(3, slide=1), row(-2050, slide=1)]
            if delay:
                rows.append(row(delay, slide=1))
        fwd, s = STICK[d]
        rows.append(row(3, fwd=fwd, side=s * side, jump=1, slide=1))
    return rows + [row(tail[0], slide=1), row(tail[1])]


def pad(ticks, side=0, fwd=0, slide=0, jump=0):
    """What a controller sends: with powerslide held the stick rolls the car in the air, without it the stick turns it."""
    return (ticks, 1, side, -fwd, 0 if slide else side, side if slide else 0, jump, 0, slide)


def turn_chain(dashes, side=1, lean=10, steer=8, tail=(12, 60)):
    """Titan's turn: hop, lean away from the turn, steer into it in the air, then dash. Powerslide + stick into the turn before
    a sideways dash, stick alone before a diagonal one. dashes: [(direction, extra ticks, roll to wait for or None)], for side = 1
    (leaning right, turning left)."""
    rows = [pad(20), pad(3, jump=1), pad(1, slide=1), pad(lean, side=side, slide=1), pad(steer, side=-side), pad(-170)]
    for i, (d, delay, wait) in enumerate(dashes):
        slide = int(len(d) == 1)
        if i:
            ticks = -2050 if wait is None else roll_wait(wait * side, above=(i > 1) == (side > 0))
            rows += [pad(3, side=-side, slide=slide), pad(ticks, side=-side, slide=slide)]
            if delay:
                rows.append(pad(delay, side=-side, slide=slide))
        fwd, s = STICK[d]
        rows.append((3, 1, s * side, -fwd, s * side, 0, 1, 0, 1))
    return rows + [pad(tail[0]), pad(tail[1])]


def send(*lines):
    path = os.path.join(LAB, "in.txt")
    deadline = time.time() + 5
    while os.path.exists(path):
        if time.time() > deadline:
            raise RuntimeError("TTLab is not reading commands: is the plugin loaded?")
        time.sleep(0.02)
    with open(path + ".tmp", "w") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(path + ".tmp", path)
    time.sleep(0.12)


def batch(trials, speed=1, start=START, timeout=60, strict=False):
    """Returns one list of per-tick dicts for each trial. strict: a trial stops as soon as the car rolls over or jumps again."""
    with open(os.path.join(LAB, "batch.txt"), "w") as f:
        for rows in trials:
            f.write("start " + " ".join(map(str, start)) + "\n")
            f.writelines(" ".join(map(str, r)) + "\n" for r in rows)
    send(f"batch batch.txt batch.csv {speed}" + (" strict" if strict else ""))
    deadline = time.time() + timeout
    while True:
        with open(os.path.join(LAB, "status.txt")) as f:
            status = f.read().strip()
        if status == "done":
            break
        if status not in ("", "running") or time.time() > deadline:
            raise RuntimeError(f"lab status: {status}")
        time.sleep(0.05)
    out = [[] for _ in trials]
    with open(os.path.join(LAB, "batch.csv")) as f:
        for r in csv.DictReader(f):
            out[int(r["trial"])].append({k: float(v) for k, v in r.items()})
    return out


def speed_of(t):
    return math.hypot(t["vx"], t["vy"])


def slip_of(t):
    """Angle between where the car points and where it goes, in degrees."""
    return (t["yaw"] - math.degrees(math.atan2(t["vy"], t["vx"])) + 180) % 360 - 180


def dash_ticks(log):
    return [i for i in range(1, len(log)) if log[i]["djumped"] > log[i - 1]["djumped"]]


def jump_ticks(log):
    return [i for i in range(1, len(log)) if log[i]["jumped"] > log[i - 1]["jumped"] and log[i]["djumped"] == log[i - 1]["djumped"]]
