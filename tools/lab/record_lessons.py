"""Records the lessons in drills/ by playing them for real in Rocket League, then checks each recording.
Needs Free Play open and the TTLab plugin loaded. Nothing here is simulated or hand-drawn."""
import json
import math
import os
import sys

from lab import batch, chain, dash_ticks, jump_ticks, slip_of, speed_of, turn_chain

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "drills")
WORDS = {"F": "FORWARD", "FL": "FORWARD-LEFT", "FR": "FORWARD-RIGHT", "L": "LEFT", "R": "RIGHT"}

# Sequences found by searching real game physics for chains that tolerate human timing, stay
# upright and keep the car pointing where it goes. They match Titan's own rule: nose down and
# level -> side dash; leaning on the left wheels -> forward-right dash (and mirrored).
F, L2, FR3, L4, FR5 = ("F", 0), ("L", 7), ("FR", 3), ("L", 12), ("FR", 8)
LESSONS = [
    ("01_lean_dash", "The lean dash", [F],
     "The base of everything: land on two wheels and dodge off the grass."),
    ("02_free_dash", "The second dash is free", [F, L2],
     "A dash rocks the car onto its front wheels: press again and it dashes without a jump."),
    ("03_zigzag", "Side, then diagonal", [F, L2, FR3],
     "Titan's rule: always dash away from the wheels that touch."),
    ("04_keep_rocking", "Keep it rocking", [F, L2, FR3, L4],
     "Same two moves again. Wait until the car rocks back onto its right wheels before the second LEFT."),
    ("05_supersonic", "Titan's chain: supersonic with no boost", [F, L2, FR3, L4, FR5],
     "LEFT, FORWARD-RIGHT, LEFT, FORWARD-RIGHT: one of Titan's favourite patterns at top speed."),
    ("06_endless", "Seven dashes: never stop", [F, L2, FR3, L4, ("FR", 14), ("L", 14), ("FR", 8)],
     "Titan chains up to 30 dashes like this. Hold supersonic for as long as you can."),
]

# The same chain made to turn, the way Titan does it. Measured: a sideways dash passes when the car is level (roll from
# +1 to -8 degrees towards the turn); any sooner and the car rolls over, there or one dash later.
TURN = [("F", 0, None), ("L", 0, 2), ("FR", 4, None), ("L", 0, 3), ("FR", 5, None)]
TURNS = [("07_turn", "Titan's turn", TURN, 40,
          "The same chain, but it turns: steer all the way through, and dash sideways when the car is level.")]


def lean_word(roll, after_diagonal):
    if after_diagonal:
        return f"once the car has rocked back onto its {'RIGHT' if roll > 0 else 'LEFT'} wheels (sooner rolls you over)"
    if abs(roll) < 10:
        return "car level, nose down"
    return f"leaning {'RIGHT' if roll > 0 else 'LEFT'} {abs(roll):.0f} deg"


def build(lid, name, seq, summary, log, turn=0):
    hits, jump = dash_ticks(log), jump_ticks(log)[0]
    end = min(len(log), hits[-1] + 70)
    t = lambda i: round(i / 120, 4)
    steps = [
        {"time": t(jump - 1), "label": "TAP JUMP", "action": "jump",
         "hint": "Short tap while rolling forward, accelerator held. Do not hold jump: you want a low hop."},
        {"time": t(jump + 14), "label": "LEAN RIGHT", "action": "lean",
         "hint": "In the air: a very short tap on your air roll button (or free air roll + stick RIGHT). The car keeps rolling until it lands: 25 to 28 degrees is right."},
    ]
    if turn:
        i = next(i for i in range(jump + 4, hits[0]) if log[i]["steer"] < 0 and not log[i]["hb"])
        steps[1]["hint"] = "In the air: a very short tap on your air roll button (or free air roll + stick RIGHT). The car keeps rolling until it lands: 25 to 28 degrees is right."
        steps[1]["time"] = t(i - 3)
        steps.append({"time": t(i + 5), "label": "STEER LEFT", "action": "steer", "dir": "L",
                      "hint": "Still in the air: let go of POWERSLIDE, stick LEFT for an instant."})
    for k, (h, (d, *_)) in enumerate(zip(hits, seq)):
        before, after = speed_of(log[h - 1]), max(speed_of(x) for x in log[h:h + 9])
        if k == 0:
            hint = "When the first wheel touches: stick up + JUMP, and hold POWERSLIDE from now on until the end of the chain."
        else:
            gap = (h - hits[k - 1]) / 120 * 1000
            hint = f"{gap:.0f} ms after the last one, {lean_word(log[h - 1]['roll'], len(seq[k - 1][0]) == 2)}: stick + JUMP again. It dashes, it does not jump."
        if turn and not k:
            hint = "When the first wheel touches: stick up + JUMP. Then hold POWERSLIDE + stick LEFT."
        if turn and k:
            hint = ("POWERSLIDE + stick LEFT, both held. Press JUMP when the car is level." if len(d) == 1 else
                    "Let go of POWERSLIDE but keep steering LEFT. Then stick FORWARD-RIGHT + JUMP.")
        gain = f"  (+{after - before:.0f} uu/s)" if after - before > 60 else ""
        steps.append({"time": t(h - 1), "label": f"DASH {k + 1}: {WORDS[d]}{gain}", "hint": hint, "action": "dash", "dir": d})
    r = math.radians
    frames = [[t(i), round(x["x"], 1), round(x["y"], 1), round(x["z"], 2), round(r(x["pitch"]), 4), round(r(x["yaw"]), 4),
               round(r(x["roll"]), 4), round(x["vx"]), round(x["vy"]), round(x["vz"]), x["thr"],
               round(x["iy"] or x["ir"], 2), round(-x["ip"], 2), int(x["jump"]), int(x["boost"]), int(x["hb"]), int(x["contacts"])]
              for i, x in enumerate(log[:end])]
    goal = max(speed_of(x) for x in log[hits[-1]:hits[-1] + 12])
    return {"schema_version": 2, "id": lid, "name": name, "kind": "lesson", "summary": summary,
            "source_replay": "recorded in game", "goal_speed": round(goal), **({"lean": [20, 30]} if lid == "01_lean_dash" else {}), **({"turn": turn} if turn else {}), "steps": steps, "frames": frames}


def main():
    # Lesson ids on the command line record only those.
    todo = [(*x[:3], 0, x[3]) for x in LESSONS] + TURNS
    todo = [x for x in todo if len(sys.argv) < 2 or x[0] in sys.argv[1:]]
    logs = batch([turn_chain(x[2]) if x[3] else chain(x[2]) for x in todo])
    failed = False
    for (lid, name, seq, turn, summary), log in zip(todo, logs):
        hits, jumps = dash_ticks(log), jump_ticks(log)
        ok = len(hits) == len(seq) and len(jumps) == 1 and all(log[h - 1]["contacts"] >= 1 for h in hits)
        after = log[hits[-1]:hits[-1] + 60]
        roll, slip = max(abs(x["roll"]) for x in after), slip_of(after[min(13, len(after) - 1)])
        ok = ok and roll < 60 and abs(slip) < 25
        turned = sum((b["yaw"] - a["yaw"] + 180) % 360 - 180 for a, b in zip(log[hits[0]:], log[hits[0] + 1:hits[-1] + 1])) if hits else 0
        ok = ok and abs(turned) >= turn
        speeds = [round(speed_of(log[h - 1])) for h in hits] + [round(max(speed_of(x) for x in log[hits[-1]:hits[-1] + 12]))]
        print("OK  " if ok else "FAIL", lid, "speeds", speeds, "gaps ms", [round((b - a) / 0.12) for a, b in zip(hits, hits[1:])],
              f"slip {slip:.0f} max roll {roll:.0f} turned {turned:.0f}")
        if not ok:
            failed = True
            continue
        with open(os.path.join(OUT, lid + ".json"), "w", encoding="utf-8") as f:
            text = json.dumps(build(lid, name, seq, summary, log, turn), separators=(",", ":"))
            f.write(text.replace("],[", "],\n[").replace('"steps"', '\n"steps"').replace('"frames"', '\n"frames"'))
    sys.exit(failed)


if __name__ == "__main__":
    main()
