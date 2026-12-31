# Recordings server

Receives the mechanics that players choose to share from TitanTrainer. Python 3.13, standard library only.
Nobody can list or read recordings through it: they are collected by the owner on the machine.

## Run
```
sudo install -d -o 10001 -g 10001 -m 700 /path/to/data
TT_DATA_FOLDER=/path/to/data docker compose up -d --build
```
It joins the Docker network `cloudflare-tunnel-network` and publishes no port: point the tunnel to `http://titantrainer-api:8080`.
Without Docker: `TT_DATA=./data python api.py`. Tests: `python tests.py`.

## Routes
| Route | |
|---|---|
| `POST /v1/recordings` | Body: the `.ttr` file, with `Content-Length`. Header `X-TT-Info`: base64url of a JSON object (4 KB at most). Header `X-TT-Token`: 64 random lowercase hex characters made by the plugin. Answers 201 `{"id"}`: the first 16 hex characters of the SHA-256 of `id` followed by the token, so the plugin knows it beforehand and can delete the clip even if it never got the answer. The same token again: the same answer, nothing counted twice. |
| `DELETE /v1/recordings/{id}` | Header `X-TT-Token`: the token it was sent with. Answers 204. Refused once the clip is accepted or used. |
| `DELETE /v1/recordings/{id}/nickname` | Same token. Erases the nickname of this install everywhere, whatever the state of its clips. Answers 204. |
| `PUT /v1/recordings/{id}/nickname` | Same token. Body: `{"nickname"}`, 1 KB at most. Gives or changes the nickname of this install. It is shown once the admin approved it; until then the approved one stays. Answers 204, `nick_taken` or `nick_limit`. Refused while uploads are paused. |
| `POST /v1/status` | Body: `{"clips": [[id, token], ...]}`, 100 clips and 16 KB at most. Answers `{"clips": {id: state}, "lessons": [keys of the lessons made from these clips], "uses": {id: [keys of the lessons made from this one]}, "nick": {"name", "shown", "refused", "why", "left"}}`. `nick` is there when one clip is known: the nickname asked for, the one shown to everybody, and the last one that could not be, with why: `taken`, `limit` or `checked` (refused by the admin). Empty texts when there is none. `left`: the changes of nickname still possible today. The state is `gone` for an unknown id or a wrong token. |
| `GET /v1/contributors` | `{"contributors": [{"nickname", "sent", "accepted", "lessons"}], "lessons": {key: [nicknames]}}`: the first 100, by lessons, then accepted clips, then clips sent. Only nicknames approved by the admin: one waiting does not hide the one approved before. Up to 60 seconds late. |
| `GET /v1/config` | `accepting`, `terms`, `max_seconds`, `max_bytes`, `per_day` and `per_day_sends` (for one install) |
| `GET /health` | For Docker |

`X-TT-Info`: `install` (32 lowercase hex characters), `name` (1 to 60 characters), `difficulty` (1 to 5), `platform` (`epic` or `steam`),
`language` (2 lowercase letters), `consent` (version of the terms), and if wanted `situation` (300) and `nickname` (32).
A nickname belongs to one install, shown or waiting, without regard to case, spaces and look-alike widths. If another one has it, the clip is kept without it.
Lengths are in Unicode characters. Line breaks and other control characters are refused, unknown keys too.

A clip is `waiting`, then `review`, `accepted`, `used` (in a lesson) or `refused`. Accepted and used clips never expire.

## Limits
| | One install | One IP | Everybody |
|---|---|---|---|
| Clips of the day still online | 5 (`quota_install`) | 10 (`quota_ip`) | 300 (`quota_total`) |
| Uploads of the day, deleted or not | 50 (`quota_sends`) | 100 (`quota_sends`) | 1000 (`quota_total`) |
| Changes of nickname of the day: given, changed or erased | 3 (`nick_limit`) | | |
| Speed (`too_fast`) | | POST, PUT and DELETE: 10 at once, then one every 6 s | 60 uploads in 60 s |

Erasing a nickname counts but is never refused: a player can leave the list at any time.
Deleting a clip of the day gives its place back; for the IP, only if the same IP sent it and deletes it.
Only accepted uploads count for the day. For the 60 in 60 s, an upload counts as soon as its body is about to be read.

## Errors
`{"error": "<code>"}`. The codes do not change.

| Code | Status | Meaning |
|---|---|---|
| `bad_request` | 400 | Malformed request |
| `bad_info` | 400 | `X-TT-Info` missing or wrong |
| `bad_file` | 400 | Not a valid recording |
| `too_long` | 400 | More than `max_seconds` |
| `incomplete` | 400 | Fewer bytes than announced |
| `old_terms` | 403 | The terms changed: ask the player again |
| `not_found` | 404 | Unknown route, unknown id or wrong token |
| `timeout` | 408 | The request took too long |
| `duplicate` | 409 | Already received from somebody else. |
| `nick_limit` | 429 | Too many changes of nickname today |
| `nick_taken` | 409 | Another player has this nickname or asked for it first |
| `accepted` | 409 | The clip was accepted: the player can no longer delete it |
| `length_required` | 411 | No `Content-Length`, or chunked |
| `too_big` | 413 | More than `max_bytes` |
| `quota_install`, `quota_ip` | 429 | Too many clips online today: delete one or wait for 00:00 UTC |
| `quota_sends`, `quota_total` | 429 | Daily limit, back at 00:00 UTC |
| `too_fast` | 429 | Wait for the number of seconds in `Retry-After` |
| `too_many_attempts` | 429 | Too many refused requests, try again in an hour |
| `server_error` | 500 | Our fault |
| `paused`, `busy` | 503 | Try again later |
| `full` | 507 | No space left |

The tunnel can also answer by itself (502, 530...), without this JSON.

## Admin
`docker exec titantrainer-api python -m admin <command>`

| Command | |
|---|---|
| `list [state]` | All recordings, or those in one state |
| `show <id>` | Everything known about one |
| `review <id>`, `accept <id>`, `refuse <id>` | Changes the state |
| `delete <id>` | Deletes the file and its row, whatever the state |
| `lesson <key> <id...>` | These clips were used in this lesson: they become `used`. A refused clip must be accepted first |
| `unlink <key> <id>` | The opposite: `accepted` again when no lesson is left |
| `approve <id>`, `unapprove <id>` | Shows or hides the current nickname of the player who sent this clip |
| `refuse-name <id>` | Refuses the nickname that waits, or else the one shown. The player is told and can ask for another |
| `contributors` | The public list, then the nicknames to check |
| `pause`, `resume` | Stops or accepts uploads (the file `paused` in the data folder) |
| `stats` | Counts and size |

Clips are looked at with `tools/recordings/clips.py`: `fetch` brings the waiting ones, `show` tells the moves and the verdict of the coach, `replay` plays the inputs again in the game, `lesson` writes a lesson file.

To get one file by hand: `docker exec titantrainer-api cat /data/recordings/<id>.ttr > <id>.ttr`

## Settings
Environment variables, to add under `environment:` in `compose.yml`.

| Name | Default | |
|---|---|---|
| `TT_TERMS` | 1 | Current version of the terms |
| `TT_MAX_BYTES`, `TT_MAX_SECONDS` | 1048576, 30 | Can only be lowered: the format has the same limits |
| `TT_PER_INSTALL`, `TT_PER_IP`, `TT_PER_DAY` | 5, 10, 300 | Clips of the UTC day still online |
| `TT_SENDS_INSTALL`, `TT_SENDS_IP`, `TT_SENDS_DAY` | 50, 100, 1000 | Uploads of the UTC day, deleted or not |
| `TT_NAMES` | 3 | Changes of nickname of the UTC day for one install |
| `TT_BURST`, `TT_REFILL` | 10, 6 | POST, PUT and DELETE per IP: this many at once, then one every so many seconds |
| `TT_PER_MINUTE` | 60 | Uploads from everybody in 60 seconds |
| `TT_MAX_IPS` | 20000 | IPs remembered at the same time, the oldest are forgotten first |
| `TT_ATTEMPTS` | 60 | Refused requests per IP and per hour |
| `TT_MAX_DATA` | 10737418240 | Size of the data folder, in bytes |
| `TT_KEEP_DAYS` | 365 | Then recordings that are not accepted or used are deleted. 0: never |
| `TT_TRUST_CF` | 1 | Client IP from `CF-Connecting-IP`. Set 0 if anything but Cloudflare can reach the server |
| `TT_WORKERS`, `TT_TIMEOUT` | 16, 20 | Simultaneous requests, seconds for a whole request |
| `TT_DATA`, `TT_PORT` | /data, 8080 | |

## Privacy
- IP addresses are never written or logged. They are counted in memory under a random salt, with the ids of the clips sent that day, all dropped at 00:00 UTC. For IPv6, the /64 counts.
- The install id is stored only as an HMAC with `server.key`, the token as a SHA-256. Leave `server.key` out of backups.
- When the last clip of a player goes away (deleted or expired), so do the nickname and the counts of this player.
- In the stored file, `name` and `created` are emptied and unknown header keys are dropped.
- Only the day of reception is stored, not the time.
- Logs: time, method, route, status, duration.

## Data folder
`recordings/<id>.ttr`, `recordings.db` (SQLite, WAL: back it up with `sqlite3 recordings.db ".backup copy.db"`, not by copying the file alone), `server.key`, `paused`.
At startup, a file without a row or a row without a file is removed. With more than 10 of them nothing is touched and a warning is logged: the database was probably lost or restored.

## Backups
`backup.sh` runs every night as root (`titantrainer-backup.service` and `.timer`, change the path in the service) and needs `rclone`, `curl` and `python3` on the host.
It expects `server/`, `data/` and `backup/` next to each other. `backup/`, readable by root only, holds:
- `rclone.conf`, with a remote named `gdrive`. With the scope `drive.file`, rclone only sees the files it created. Losing this file and the OAuth client means losing access from rclone, not the files;
- `key`: the password of the `secret` remote, in clear. **Keep a copy away from this machine**: without it the backups cannot be read;
- `ntfy`, optional: the name of an [ntfy.sh](https://ntfy.sh) topic. One alert a night when the last good copy is more than 2 days old. Nothing warns you if the whole machine is off;
- `last-success`, whose date is the last good copy.

Everything is encrypted before it leaves, file names included, by a second remote named `secret`, of type `crypt`, over `gdrive:TitanTrainer`. To make it, as root in `backup/`:
```
(umask 077; openssl rand -hex 32 > key)
RCLONE_CONFIG=$PWD/rclone.conf rclone config create secret crypt remote=gdrive:TitanTrainer password="$(rclone obscure - < key)" --no-obscure > /dev/null
```

The recordings are mirrored, deletions included and without the Drive trash. The database is copied to a new file each day, kept 7 days.
Nothing is changed on the drive if a file of the database is missing on the disk, or if more than 25 recordings would be deleted at once: check why, then run `rclone sync` by hand.
`server.key` and `paused` are not copied.

To restore: on a new machine, first make the `gdrive` remote with the same OAuth client, then `secret` as above with the saved key. Stop the container, `rclone copy secret:recordings data/recordings`, copy the latest `secret:db` file to `data/recordings.db` (and remove `-wal` and `-shm`), `chown -R 10001:10001 data`, start.
Without the old `server.key`, players keep their clips (the tokens still work) but count as new players for the limits.

## New clips
`notify.sh` runs every hour from 9:05 to 22:05 as root (`titantrainer-notify.service` and `.timer`, change the path in the service). It uses the `ntfy` file of the backups, and does nothing without it.
One message when clips or nicknames arrived since the last one: how many are new, how many are waiting. No name, nickname or id is sent. `backup/told` holds the ids already told, and a hash of the nicknames. A message that could not leave is sent the next hour.
