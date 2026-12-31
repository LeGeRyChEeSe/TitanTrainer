#!/bin/bash
# Nightly encrypted copy to a cloud drive, run as root by titantrainer-backup.timer. See README.md, Backups.
set -uo pipefail
cd "$(dirname "$(readlink -f "$0")")/.." || exit 1
state=${BACKUP_STATE:-$PWD/backup} data=${BACKUP_DATA:-$PWD/data} remote=${BACKUP_REMOTE:-secret:}
export RCLONE_CONFIG=$state/rclone.conf RCLONE_DRIVE_USE_TRASH=false
db=$state/recordings-$(date -u +%F).db

copy() {
  # The container makes the copy: opening the live database as root could leave files it cannot write.
  docker exec titantrainer-api python -c '
import sqlite3, sys
copy = sqlite3.connect(":memory:")
sqlite3.connect("file:/data/recordings.db?mode=ro", uri=True).backup(copy)
sys.stdout.buffer.write(copy.serialize())' > "$db" || return 1
  # Never mirror a damaged folder over a good backup.
  python3 - "$db" "$data/recordings" <<'P' || return 1
import os, sqlite3, sys
db = sqlite3.connect(f"file:{sys.argv[1]}?immutable=1", uri=True)
assert db.execute("PRAGMA integrity_check").fetchone()[0] == "ok", "damaged database"
missing = [i for i, in db.execute("SELECT id FROM recordings") if not os.path.exists(f"{sys.argv[2]}/{i}.ttr")]
assert not missing, f"{len(missing)} files missing"
P
  # Too many deletions at once: stop before the first one. --max-delete alone would delete 25 every night.
  rclone mkdir "${remote}recordings" && names=$(rclone lsf --files-only "${remote}recordings") || return 1
  gone=$(comm -23 <(sort <<< "$names") <(ls "$data/recordings" | sort) | grep -c .)
  [ "$gone" -le 25 ] || { echo "$gone deletions, stopped"; return 1; }
  rclone copy "$db" "${remote}db" &&
  rclone sync --max-delete 25 --include '*.ttr' "$data/recordings" "${remote}recordings" &&
  rclone delete --min-age 156h "${remote}db" &&
  rclone cryptcheck --include '*.ttr' "$data/recordings" "${remote}recordings"
}

copy; result=$?
rm -f "$state"/recordings-*.db
if [ $result = 0 ]; then touch "$state/last-success"; echo "backup done"; exit 0; fi
echo "backup failed"
# Alert once a day when the last good copy is more than 2 days old.
if [ -s "$state/ntfy" ] && [ -z "$(find "$state/last-success" -mmin -2880 2>/dev/null)" ]; then
  curl -fsS -m 20 -H "Title: Sauvegarde en retard" -d "Aucune sauvegarde réussie depuis plus de 2 jours." "${BACKUP_NTFY:-https://ntfy.sh}/$(cat "$state/ntfy")" > /dev/null
fi
exit 1
