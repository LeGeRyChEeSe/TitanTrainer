# Drill JSON Format (version 2)

The lessons in `drills/*.json` are built into the plugin. To add your own, put a file with a new `id` in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\`. Lessons are listed by file name. Version 1 files are skipped with a message in the `F6` console.

```json
{
  "schema_version": 2,
  "id": "03_zigzag",
  "name": "Side, then diagonal",
  "kind": "lesson",
  "summary": "Shown before the attempt.",
  "source_replay": "recorded in game",
  "goal_speed": 2028,
  "steps": [
    { "time": 1.0333, "label": "DASH 1: FORWARD", "hint": "...", "action": "dash", "dir": "F" }
  ],
  "frames": [[0.0, 0.0, -3500.0, 17.0, 0.0, 1.5708, 0.0, 0, 1000, 0, 1, 0, 0, 0, 0, 0, 4]]
}
```

- `id`: a built-in lesson also has its moving picture under that name in `drills/previews`, listed in `TitanTrainer.rc`. For your own lessons the menu shows a drawn car instead.
- `kind`: `lesson` (demo and practice) or `titan` (replay clip, watch only).
- `lean` (optional): `[min, max]`, the right lean when the first wheel lands, in degrees. 25 to 28 when missing. Give the range for the shortest hop: in practice the plugin raises it with the height of the player's jump, except in a turning lesson.
- `pack` (optional): the pack it belongs to in the menu. `titan_dash` for lessons and `titan_replays` for clips when missing. The name of a new pack goes in `LangStrings.inc` and `Packs()`.
- `turn` (optional): a turning lesson. Degrees the nose must turn, from the first dash to the last, towards the sideways dashes.
- `steps`: sorted by `time` in seconds. Steps with `"action": "dash"` form the sequence to perform; `dir` is `F`, `FL`, `FR`, `L`, `R`, `B`, `BL` or `BR`.
- `frames` columns: `t, x, y, z, pitch, yaw, roll, vx, vy, vz, throttle, stickX, stickY, jump, boosting, handbrake, contacts`.
  - Unreal units; angles in radians, pitch > 0 nose up, roll > 0 right side down.
  - `stickX` > 0 right, `stickY` > 0 up. `contacts` is the number of wheels touching (unknown in replays).
