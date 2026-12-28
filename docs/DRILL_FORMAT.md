# Drill JSON Format Specification

Each drill stored in `drills/*.json` (and installed to `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\`) describes one self-contained movement sequence extracted from a `.replay` or authored manually.

## Schema (Version 1)

```json
{
  "schema_version": 1,
  "id": "titan_kickoff_01",
  "name": "Kickoff Acceleration #1",
  "category": "kickoff",
  "difficulty": "easy",
  "source_replay": "ce2e555d-a01a-44f7-971b-1fe874a6472d.replay",
  "target_player": "Titan",
  "duration": 2.4,
  "fps": 60,
  "ball_start": { "x": 0.0, "y": 0.0, "z": 92.75 },
  "steps": [
    {
      "time": 0.0,
      "label": "Boost & Align",
      "hint": "Hold Boost + Throttle toward the ball line",
      "action": "boost"
    }
  ],
  "frames": [
    {
      "t": 0.0,
      "x": 2048.0, "y": -2560.0, "z": 17.0,
      "pitch": 0.0, "yaw": 2.356, "roll": 0.0,
      "vx": -100.0, "vy": 100.0, "vz": 0.0,
      "boost": 33,
      "throttle": 1.0,
      "steer": 0.0,
      "jump": false,
      "boosting": true,
      "handbrake": false
    }
  ]
}
```

## Field Notes

- **Positions (`x, y, z`) & Velocities (`vx, vy, vz`)**: Rocket League world units (Unreal units).
- **Rotations (`pitch, yaw, roll`)**: Radians.
- **Boost**: Integer `0..100`.
- **Throttle / Steer**: Normalized floats `-1.0..1.0`.
- **Steps**: Sorted by `time` (seconds from drill start). Used for numbered 3D trajectory markers, HUD guidance, and automatic pauses in *Step-by-Step* mode.

## Index File (`drills/index.json`)

The extractor writes an `index.json` manifest listing all generated drills for easy inspection by scripts and release tooling.
