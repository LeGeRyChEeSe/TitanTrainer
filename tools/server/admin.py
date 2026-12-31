"""python -m admin <command>
list [state] | show <id> | review <id> | accept <id> | refuse <id> | delete <id>
lesson <key> <id...> | unlink <key> <id> | approve <id> | unapprove <id> | refuse-name <id> | contributors
pause | resume | stats"""
import contextlib
import os
import sys
import unicodedata

from store import STATES, Settings, Store, Wrong

COMMANDS = {"list": (0, 1), "show": (1, 1), "review": (1, 1), "accept": (1, 1), "refuse": (1, 1), "delete": (1, 1), "lesson": (2, 99), "unlink": (2, 2),
            "approve": (1, 1), "unapprove": (1, 1), "refuse-name": (1, 1), "contributors": (0, 0), "pause": (0, 0), "resume": (0, 0), "stats": (0, 0)}  # name: how many arguments


def plain(value):
    """Player text goes to a terminal: without control characters it cannot move the cursor or hide a line."""
    return "".join(c for c in str("" if value is None else value) if unicodedata.category(c)[0] != "C" and c not in "\u2028\u2029")


def main(args):
    command, rest = (args[0], args[1:]) if args else ("", [])
    least, most = COMMANDS.get(command, (1, 0))
    if not least <= len(rest) <= most:
        return __doc__
    os.umask(0o077)
    sys.stdout.reconfigure(errors="replace")
    settings = Settings.from_env()
    if not os.path.exists(os.path.join(settings.data, "recordings.db")):
        return "no database in " + settings.data
    with contextlib.closing(Store(settings)) as store:
        try:
            run(store, command, rest)
        except Wrong as e:
            return plain(e)


def run(store, command, rest):
    db = store.db
    if command == "list":
        if rest and rest[0] not in STATES:
            raise Wrong("states: " + ", ".join(STATES))
        for r in db.execute("SELECT * FROM recordings WHERE state = ? OR ? IS NULL ORDER BY received, rowid", (rest or [None]) * 2):
            print(r["id"], r["received"], f"{r['state']:8} {r['difficulty']}/5 {r['seconds']:5.1f}s", plain(r["name"]), f"({plain(r['nickname'])})" if r["nickname"] else "")
    elif command == "show":
        row = store._row(rest[0])
        player = db.execute("SELECT * FROM players WHERE install = ?", (row["install"],)).fetchone()
        for k in row.keys():
            if k not in ("token", "install"):
                print(f"{k + ':':12}{plain(row[k])}")
        print(f"{'lessons:':12}{', '.join(r['lesson'] for r in db.execute('SELECT lesson FROM lesson_clips WHERE clip = ? ORDER BY 1', rest))}")
        print(f"{'player:':12}{plain(player['nickname']) or 'no nickname'}, {'approved' if player['nickname'] and player['nickname'] == player['approved'] else 'not approved'}{', still shown as ' + plain(player['approved']) if player['approved'] and player['approved'] != player['nickname'] else ''}, {player['sent']} sent")
        print(f"{'file:':12}{store.path(row['id'])}")
    elif command in ("review", "accept", "refuse"):
        state = {"accept": "accepted", "refuse": "refused"}.get(command, command)
        store.move(rest[0], state)
        print(rest[0], state)
    elif command == "delete":
        store.delete(rest[0])
        print("deleted", rest[0])
    elif command == "lesson":
        store.link(rest[0], rest[1:])
        print("linked to", rest[0] + ":", *rest[1:])
    elif command == "unlink":
        store.unlink(*rest)
        print("unlinked, now", store._row(rest[1])["state"])
    elif command in ("approve", "unapprove"):
        print(command + "d:", plain(store.approve(rest[0], command == "approve")))
    elif command == "refuse-name":
        print("refused:", plain(store.refuse_nickname(rest[0])))
    elif command == "contributors":
        for r in store.contributors():
            print(f"{r['lessons']:3} lessons {r['accepted']:3} accepted {r['sent']:4} sent  {plain(r['nickname'])}")
        for r in db.execute("SELECT nickname, approved, (SELECT MAX(id) FROM recordings r WHERE r.install = p.install) AS id FROM players p WHERE nickname IS NOT approved AND nickname IS NOT NULL ORDER BY nickname"):
            print("not approved:", r["id"], plain(r["nickname"]), f"(shown until then: {plain(r['approved'])})" if r["approved"] else "")
    elif command == "stats":
        def groups(column):
            return ", ".join(f"{plain(k)} {n}" for k, n in db.execute(f"SELECT {column}, COUNT(*) FROM recordings GROUP BY 1 ORDER BY 2 DESC"))

        def one(sql, *values):
            return db.execute(sql, values).fetchone()[0]
        today, s = store.today(), store.s
        print(f"recordings: {one('SELECT COUNT(*) FROM recordings')}\nstates: {groups('state')}\nplatforms: {groups('platform')}\nlanguages: {groups('language')}")
        print(f"players: {one('SELECT COUNT(*) FROM players')}\nlessons: {one('SELECT COUNT(*) FROM lessons')}")
        print(f"today: {one('SELECT COUNT(*) FROM recordings WHERE received = ?', today)} of {s.per_day}, sends: {one('SELECT COALESCE(SUM(count), 0) FROM sent WHERE day = ? AND who = ?', today, '')} of {s.sends_day}")
        print(f"size: {store.size() / 1e6:.1f} MB of {s.max_data / 1e6:.0f}\nuploads: {'paused' if store.paused else 'open'}")
    else:
        store.pause(command == "pause")
        print("uploads:", "paused" if store.paused else "open")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
