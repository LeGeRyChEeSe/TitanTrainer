// Checks plugin/Share.cpp without the game: cl /std:c++20 /EHsc /utf-8 /DNOMINMAX /I..\..\plugin share_test.cpp ..\..\plugin\Share.cpp
#include "Share.h"

#include <cstdio>
#include <random>

using namespace Share;
static int bad = 0;
static void Check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok " : "BAD", what); bad += !ok; }

int main() {
    const int64_t now = 1798700000; // 2026-12-31
    const std::string token(64, 'b'), id = IdOf(token), install(32, 'c');
    Door d;
    Check(ReadDoor("{\"open\":true,\"host\":\"a.example.com\"}", d) && d.open && d.host == "a.example.com", "open door");
    Check(!ReadDoor("{\"open\":true,\"host\":\"a.com/x\"}", d) && !ReadDoor("{\"open\":true,\"host\":\"user@a.com\"}", d) && !ReadDoor("{\"open\":1,\"host\":\"a.com\"}", d) && !ReadDoor("<html>", d) && !ReadDoor("", d), "wrong doors");

    Book b;
    b.install = install;
    b.nick = "Zo\xC3\xAB \"[{\\";
    b.terms = 1;
    Clip c;
    c.take = "20261231-000000.ttr";
    c.name = "[[[[[[[[[[[[{{{{{{{{{{{{\"\\ \xE6\x97\xA5";
    c.note = "}}]] , : \\\" end\\";
    c.difficulty = 3;
    c.token = token;
    c.id = id;
    c.seconds = 12.34f;
    c.cited = true;
    b.clips.push_back(c);
    Book back;
    Check(ReadBook(WriteBook(b), back) && WriteBook(back) == WriteBook(b) && back.clips.size() == 1 && back.clips[0].name == c.name && back.clips[0].note == c.note && back.nick == b.nick, "any text is read back the same");
    std::printf("INFO %s\n", Info(b, c, true, "fr").c_str()); // read by tools/recordings/test.py's neighbour: see the server's parse_info

    Clip s = c;
    Sent(s, 201, 0, "{\"id\":\"" + id + "\"}", now);
    Check(s.sent() && s.state == State::Waiting && s.day == Day(now), "sent");
    s = c;
    Sent(s, 201, 0, "{\"id\":\"../../x\"}", now);
    Check(!s.sent() && s.state == State::Queued && s.retryAt == now + 60, "a strange answer is asked again");
    s = c;
    for (int k = 0; k < 6; ++k) Sent(s, 0, 0, "", now);
    Check(s.state == State::Queued && s.retryAt == now + 7200, "no answer: longer and longer, never given up");
    Sent(s = c, 429, 0, "{\"error\":\"quota_install\"}", now);
    Check(s.state == State::Queued && Day(s.retryAt) == Day(now + 86400), "quota: the next day");
    Sent(s = c, 429, 500, "{\"error\":\"too_fast\"}", now);
    Check(s.retryAt == now + 500, "Retry-After");
    Sent(s = c, 429, 2000000000, "{\"error\":\"too_fast\"}", now);
    Check(s.retryAt == now + 7200, "Retry-After too long");
    Sent(s = c, 409, 0, "{\"error\":\"duplicate\"}", now);
    Check(s.state == State::Failed && s.problem == "duplicate" && !s.maybe, "sent by somebody else");
    Sent(s = c, 530, 0, "<html>error code: 1033</html>", now);
    Check(s.state == State::Queued && s.problem.empty() && s.maybe, "the tunnel alone answers");
    Check(WasDeleted(204, "") == Deleted::Yes && WasDeleted(404, "{\"error\":\"not_found\"}") == Deleted::Yes && WasDeleted(404, "<html>") == Deleted::NotNow && WasDeleted(409, "{\"error\":\"accepted\"}") == Deleted::Kept && WasDeleted(0, "") == Deleted::NotNow, "deletion");

    Sent(b.clips[0], 201, 0, "{\"id\":\"" + id + "\"}", now);
    Check(Asked(b) == "{\"clips\":[[\"" + id + "\",\"" + token + "\"]]}", "status request");
    Check(SentToday(b, now) == 1 && SentToday(b, now + 86400) == 0, "clips of the day");
    Check(ReadStatus(b, "{\"clips\":{\"" + id + "\":\"accepted\"},\"lessons\":[]}") && b.clips[0].state == State::Accepted, "status");
    Check(!ReadStatus(b, "{\"clips\":{\"" + id + "\":\"queued\"}}") && !ReadStatus(b, "<html>") && b.clips[0].state == State::Accepted, "wrong status");
    Check(Random(16).size() == 32 && Random(16) != Random(16) && IdOf(std::string(64, '7')) == "abceec5f0a9c2d01", "random numbers, id as the server makes it");

    ReadStatus(b, "{\"clips\":{},\"lessons\":[\"08_x\",\"09_y\"]}");
    Check(b.lessons.size() == 2 && ReadBook(WriteBook(b), back) && back.lessons == b.lessons, "lessons made from the clips");
    const std::string asked = "{\"clips\":{\"" + id + "\":\"used\"},\"lessons\":[\"08_x\"]";
    Check(ReadStatus(b, asked + ",\"uses\":{\"" + id + "\":[\"08_x\"]}}") && b.clips[0].lessons.size() == 1 && ReadBook(WriteBook(b), back) && back.clips[0].lessons == b.clips[0].lessons, "lesson of a clip");
    Check(!ReadStatus(b, asked + "}") && !ReadStatus(b, "{\"clips\":{},\"uses\":{}}") && b.clips[0].lessons.size() == 1, "nothing said about this clip");
    Check(ReadStatus(b, asked + ",\"uses\":{}}") && b.clips[0].lessons.empty() && !ReadStatus(b, asked + ",\"uses\":[1]}"), "no longer in a lesson");
    const std::string said = asked + ",\"nick\":{\"name\":\"Zo\\u00eb\",\"shown\":\"Bob\",\"refused\":\"X\",\"why\":\"taken\",\"left\":2}}";
    b.nick = "old";
    b.clips[0].state = State::Queued;
    b.clips[0].cited = true;
    ReadStatus(b, said);
    Check(b.nick == "old", "a nickname about to leave is kept");
    b.clips[0].state = State::Used;
    Check(ReadStatus(b, said) && b.nick == "Zo\xC3\xAB" && b.shown == "Bob" && b.nickNo == "X" && b.nickWhy == "taken" && b.nickLeft == 2 && !ReadStatus(b, said), "nickname");
    Check(ReadBook(WriteBook(b), back) && back.nick == b.nick && back.shown == "Bob" && back.nickNo == "X" && back.nickWhy == "taken", "nickname kept");
    Check(ReadStatus(b, asked + ",\"nick\":{\"name\":\"\",\"shown\":\"\",\"refused\":\"\",\"why\":\"\"}}") && b.nick.empty() && b.shown.empty() && b.nickNo.empty() && b.nickWhy.empty() && b.nickLeft == -1, "no nickname");
    Check(Named("a\"b") == "{\"nickname\":\"a\\\"b\"}", "nickname request");
    Check(WasRenamed(204, "") == Renamed::Yes && WasRenamed(409, "{\"error\":\"nick_taken\"}") == Renamed::Taken && WasRenamed(429, "{\"error\":\"nick_limit\"}") == Renamed::Limit && WasRenamed(429, "{\"error\":\"too_fast\"}") == Renamed::NotNow && WasRenamed(404, "{\"error\":\"not_found\"}") == Renamed::Gone && WasRenamed(404, "<html>") == Renamed::NotNow && WasRenamed(503, "{\"error\":\"paused\"}") == Renamed::NotNow, "nickname answers");
    Board who;
    Check(ReadBoard("{\"contributors\":[{\"nickname\":\"Zo\xC3\xAB\",\"sent\":9,\"accepted\":2,\"lessons\":1},{\"nickname\":\"\",\"sent\":-5}],\"lessons\":{\"08_x\":[\"Zo\xC3\xAB\"]}}", who) && who.people.size() == 1 && who.people[0].sent == 9 && who.lessons["08_x"].size() == 1, "contributors");
    Check(ReadBoard("{\"contributors\":[{\"nickname\":\"Zo\\u00eb \\ud83d\\ude00\"},{\"nickname\":\"\\ud83dx\\udc00\"}]}", who) && who.people[0].nick == "Zo\xC3\xAB \xF0\x9F\x98\x80" && who.people[1].nick == "?x?", "accents as the server writes them");
    Check(!ReadBoard("{\"contributors\":[{\"nickname\":\"\\u00g1\"}]}", who) && !ReadBoard("{\"a\":\"\\u00", who), "broken accents");
    who.people.resize(1);
    Check(!ReadBoard("<html>", who) && !ReadBoard("{\"contributors\":3}", who) && who.people.size() == 1, "wrong contributors");

    std::mt19937 g(1);
    const std::string good = WriteBook(b);
    int read = 0;
    for (int i = 0; i < 60000; ++i) {
        std::string t = good;
        for (int n = 1 + g() % 6; n--;) switch (g() % 3) {
            case 0: t[g() % t.size()] = static_cast<char>(g()); break;
            case 1: t.erase(g() % t.size(), g() % 40); break;
            default: t.insert(g() % t.size(), 1, "[]{}\",:\\"[g() % 8]);
        }
        Book x;
        read += ReadBook(t, x);
    }
    std::printf("60000 damaged files, %d still read, no crash\n%d bad\n", read, bad);
    return bad != 0;
}
