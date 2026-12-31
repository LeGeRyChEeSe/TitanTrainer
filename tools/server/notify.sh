#!/bin/bash
# Tells the owner's phone that new clips or nicknames are waiting, run as root by titantrainer-notify.timer. See README.md, New clips.
# Only a number leaves the machine: no name, no nickname, no id.
set -uo pipefail
cd "$(dirname "$(readlink -f "$0")")/.." || exit 1
state=${BACKUP_STATE:-$PWD/backup}
[ -s "$state/ntfy" ] || exit 0

list=$(docker exec titantrainer-api python -m admin list waiting) || { echo "no answer from the server"; exit 1; }
names=$(docker exec titantrainer-api python -m admin contributors) || { echo "no answer from the server"; exit 1; }
clips=$(cut -d ' ' -f 1 <<< "$list" | grep -E '^[0-9a-f]{16}$')
# A changed nickname is a new one, the same one after another clip is not: the id is left out. Only a hash is written down.
names=$(grep '^not approved: ' <<< "$names" | cut -d ' ' -f 4- | while IFS= read -r n; do printf 'name-%s\n' "$(printf '%s' "$n" | sha256sum | cut -c 1-16)"; done)
waiting=$(printf '%s\n' "$clips" "$names" | grep . | sort -u)
touch "$state/told"
new=$(comm -23 <(printf '%s\n' "$waiting") "$state/told" | grep .)
count() { # lines, start of the counted ones, word before, word
  local n; n=$(grep -c "^$2" <<< "$1")
  case $n in 0) ;; 1) echo "1 $3$4" ;; *) echo "$n ${3:+nouveaux }$4s" ;; esac
}
both() { [ -n "$1" ] && [ -n "$2" ] && echo "$1, $2" || echo "$1$2"; }
if [ -n "$new" ]; then
  title=$(both "$(count "$new" '[0-9a-f]' 'nouveau ' clip)" "$(count "$new" name- 'nouveau ' pseudo)")
  total=$(both "$(count "$waiting" '[0-9a-f]' '' clip)" "$(count "$waiting" name- '' pseudo)")
  # Nothing is written down when the message does not leave: the next run tries again.
  curl -fsS -m 20 -H "Title: $title" -d "En attente de vérification : $total." "${BACKUP_NTFY:-https://ntfy.sh}/$(cat "$state/ntfy")" > /dev/null || { echo "message not sent"; exit 1; }
  echo "told: $title. Waiting: $total"
fi
printf '%s\n' "$waiting" > "$state/told.new" && mv "$state/told.new" "$state/told"
