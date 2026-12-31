#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#include "DrillData.h"
#include "Share.h"
#include "Text.h"

#include <algorithm>
#include <cmath>

namespace Share {
namespace {

using TitanTrainerData::MiniJson::Value;
constexpr int64_t kDay = 86400;
constexpr const char* kStates[] = { "queued", "failed", "dropped", "waiting", "review", "accepted", "used", "refused", "gone" };

bool Parse(const std::string& json, Value& root, size_t most) {
    if (json.size() > most) return false;
    int depth = 0;
    bool text = false; // what the player wrote may hold any bracket
    for (size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (text) { if (c == '\\') ++i; else text = c != '"'; }
        else if (c == '"') text = true;
        else if ((c == '[' || c == '{') && ++depth > 10) return false; // nothing nested deeply
        else if (c == ']' || c == '}') --depth;
    }
    return TitanTrainerData::MiniJson::Parser(json).parse(root) && root.type == Value::Type::Object;
}

std::string Get(const Value& v, const char* key) { const Value* t = v.find(key); return t ? t->asString() : std::string(); }
double Num(const Value& v, const char* key) { const Value* t = v.find(key); return t && t->type == Value::Type::Number && std::isfinite(t->n) ? t->n : 0.0; }

std::vector<std::string> Texts(const Value* v, int letters) {
    std::vector<std::string> out;
    if (v && v->type == Value::Type::Array)
        for (const Value& t : v->arr) if (std::string text = Text::Clean(t.asString(), letters); !text.empty() && out.size() < 100) out.push_back(std::move(text));
    return out;
}

std::string Quote(const std::string& t) {
    std::string out = "\"";
    for (char c : t) {
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
    }
    return out + "\"";
}

std::string ToHex(const unsigned char* raw, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; ++i) { out += "0123456789abcdef"[raw[i] >> 4]; out += "0123456789abcdef"[raw[i] & 15]; }
    return out;
}

bool Hex(const std::string& t, size_t n) { return t.size() == n && t.find_first_not_of("0123456789abcdef") == std::string::npos; }

// Only a letter or two of what the server says: it is shown to nobody, and compared.
std::string Problem(const std::string& t) { return t.size() <= 24 && t.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == std::string::npos ? t : std::string(); }

std::string Refusal(const std::string& body) {
    Value root;
    return Parse(body, root, 4096) ? Problem(Get(root, "error")) : std::string();
}

int StateOf(const std::string& t) {
    for (int i = 0; i < static_cast<int>(std::size(kStates)); ++i) if (t == kStates[i]) return i;
    return -1;
}

std::string Base64(const std::string& t) {
    static const char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < t.size(); i += 3) {
        const size_t n = std::min<size_t>(3, t.size() - i);
        uint32_t v = 0;
        for (size_t k = 0; k < 3; ++k) v = v << 8 | (k < n ? static_cast<unsigned char>(t[i + k]) : 0);
        for (size_t k = 0; k <= n; ++k) out += kLetters[(v >> (18 - 6 * k)) & 63];
    }
    return out;
}

} // namespace

bool ReadDoor(const std::string& json, Door& out) {
    Value root;
    if (!Parse(json, root, 4096)) return false;
    const Value* open = root.find("open");
    const std::string host = Get(root, "host");
    if (!open || open->type != Value::Type::Bool || host.size() < 4 || host.size() > 100 || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos) return false;
    out = { open->b, host };
    return true;
}

static std::string List(const std::vector<std::string>& all) {
    std::string out = "[";
    for (const std::string& t : all) out += (out.size() > 1 ? "," : "") + Quote(t);
    return out + "]";
}

std::string WriteBook(const Book& b) {
    std::string out = "{\"format\":1,\"install\":" + Quote(b.install) + ",\"nick\":" + Quote(b.nick) + ",\"shown\":" + Quote(b.shown) + ",\"nickNo\":" + Quote(b.nickNo) + ",\"nickWhy\":" + Quote(b.nickWhy) + ",\"terms\":" + std::to_string(b.terms) + ",\"clips\":[";
    for (size_t i = 0; i < b.clips.size(); ++i) {
        const Clip& c = b.clips[i];
        out += i ? ",\n{" : "\n{";
        for (const auto& [k, v] : { std::pair<const char*, const std::string*>{ "take", &c.take }, { "id", &c.id }, { "token", &c.token }, { "name", &c.name }, { "note", &c.note }, { "day", &c.day }, { "problem", &c.problem } })
            out += std::string("\"") + k + "\":" + Quote(*v) + ",";
        out += std::string("\"state\":\"") + kStates[static_cast<int>(c.state)] + "\",\"cited\":" + (c.cited ? "1" : "0") + ",\"difficulty\":" + std::to_string(c.difficulty) + ",\"hundredths\":" + std::to_string(std::lround(c.seconds * 100)) +
               ",\"retry\":" + std::to_string(c.retryAt) + ",\"tries\":" + std::to_string(c.tries) + ",\"maybe\":" + (c.maybe ? "1" : "0") + ",\"lessons\":" + List(c.lessons) + "}";
    }
    return out + "\n],\"lessons\":" + List(b.lessons) + "}\n";
}

bool ReadBook(const std::string& json, Book& out) {
    Value root;
    if (!Parse(json, root, 2 << 20)) return false;
    Book b;
    b.install = Get(root, "install");
    if (!Hex(b.install, 32)) b.install.clear();
    b.nick = Text::Clean(Get(root, "nick"), kNickLetters);
    b.shown = Text::Clean(Get(root, "shown"), kNickLetters);
    b.nickNo = Text::Clean(Get(root, "nickNo"), kNickLetters);
    b.nickWhy = Text::Clean(Get(root, "nickWhy"), 10);
    b.terms = static_cast<int>(std::clamp(Num(root, "terms"), 0.0, 1000.0));
    const Value* clips = root.find("clips");
    if (!clips || clips->type != Value::Type::Array) return false;
    for (const Value& v : clips->arr) {
        Clip c;
        c.take = Text::Clean(Get(v, "take"), 100);
        c.id = Get(v, "id");
        c.token = Get(v, "token");
        c.name = Text::Clean(Get(v, "name"), 60);
        c.note = Text::Clean(Get(v, "note"), kNoteLetters);
        c.day = Text::Clean(Get(v, "day"), 10);
        c.problem = Problem(Get(v, "problem"));
        c.cited = Num(v, "cited") == 1.0;
        c.difficulty = static_cast<int>(std::clamp(Num(v, "difficulty"), 0.0, 5.0));
        c.seconds = static_cast<float>(std::clamp(Num(v, "hundredths"), 0.0, 1e6) / 100);
        c.retryAt = static_cast<int64_t>(std::clamp(Num(v, "retry"), 0.0, 1e11));
        c.tries = static_cast<int>(std::clamp(Num(v, "tries"), 0.0, 1e6));
        const int state = StateOf(Get(v, "state"));
        c.maybe = Num(v, "maybe") == 1.0;
        c.lessons = Texts(v.find("lessons"), 60);
        if (state < 0 || c.name.empty() || !Hex(c.token, 64) || c.id != IdOf(c.token)) continue;
        if (state == static_cast<int>(State::Queued) && (c.take.empty() || c.difficulty < 1)) continue;
        c.state = static_cast<State>(state);
        if (b.clips.size() < kMostClips) b.clips.push_back(std::move(c));
    }
    b.lessons = Texts(root.find("lessons"), 60);
    out = std::move(b);
    return true;
}

std::string Random(int bytes) {
    std::vector<unsigned char> raw(bytes);
    return BCryptGenRandom(nullptr, raw.data(), static_cast<ULONG>(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? ToHex(raw.data(), raw.size()) : "";
}

std::string IdOf(const std::string& token) {
    std::string text = "id" + token;
    unsigned char hash[32];
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<unsigned char*>(text.data()), static_cast<ULONG>(text.size()), hash, sizeof(hash)) == 0 ? ToHex(hash, 8) : "";
}

std::string Info(const Book& b, const Clip& c, bool epic, const std::string& language) {
    std::string json = "{\"install\":" + Quote(b.install) + ",\"name\":" + Quote(c.name) + ",\"difficulty\":" + std::to_string(c.difficulty) + ",\"platform\":\"" + (epic ? "epic" : "steam") + "\",\"language\":" + Quote(language) + ",\"consent\":" + std::to_string(b.terms);
    if (!c.note.empty()) json += ",\"situation\":" + Quote(c.note);
    if (c.cited && !b.nick.empty()) json += ",\"nickname\":" + Quote(b.nick);
    return Base64(json + "}");
}

std::string Asked(const Book& b) {
    std::string out;
    size_t n = 0;
    for (const Clip& c : b.clips) if (c.sent() && c.state != State::Gone && n++ < kMostAsked) out += (out.empty() ? "" : ",") + ("[\"" + c.id + "\",\"" + c.token + "\"]");
    return out.empty() ? out : "{\"clips\":[" + out + "]}";
}

int64_t Again(int tries) {
    constexpr int kWaits[] = { 60, 300, 1800, 7200 };
    return kWaits[std::clamp(tries - 1, 0, 3)];
}

void Sent(Clip& c, int status, int wait, const std::string& body, int64_t now) {
    if (status == 201) {
        Value root;
        const bool read = Parse(body, root, 4096);
        if (read && Get(root, "id") == c.id) {
            c.day = Day(now);
            c.state = State::Waiting;
            c.problem.clear();
            c.retryAt = c.tries = 0;
            c.maybe = false;
            return;
        }
        status = 0; // asked again: the server gives the same clip back
    }
    const std::string why = status ? Refusal(body) : "";
    c.problem = why;
    c.maybe |= why.empty() || why == "server_error" || why == "timeout"; // a clear refusal keeps nothing
    ++c.tries;
    for (const char* never : { "bad_info", "bad_file", "too_long", "too_big", "duplicate" }) if (why == never) { c.state = State::Failed; return; }
    const int64_t usual = Again(c.tries);
    if (why.rfind("quota_", 0) == 0) c.retryAt = (now / kDay + 1) * kDay + 60 + now % 600; // the places of the next day; not everybody at once
    else if (why == "too_many_attempts") c.retryAt = now + 3600;
    else if (why == "old_terms") c.retryAt = now + 3600; // a new version of the plugin asks again
    else c.retryAt = now + std::max<int64_t>(usual, std::clamp(wait, 0, 7200));
}

std::string Named(const std::string& nick) { return "{\"nickname\":" + Quote(nick) + "}"; }

Renamed WasRenamed(int status, const std::string& body) {
    const std::string why = status == 404 || status == 409 || status == 429 ? Refusal(body) : "";
    return status == 204 ? Renamed::Yes : why == "nick_limit" ? Renamed::Limit : why == "nick_taken" ? Renamed::Taken : why == "not_found" ? Renamed::Gone : Renamed::NotNow;
}

Deleted WasDeleted(int status, const std::string& body) {
    const std::string why = status == 404 || status == 409 ? Refusal(body) : "";
    if (status == 204 || why == "not_found") return Deleted::Yes; // or it was gone already
    return why == "accepted" ? Deleted::Kept : Deleted::NotNow;
}

bool ReadStatus(Book& b, const std::string& body) {
    Value root;
    if (!Parse(body, root, 64 * 1024)) return false;
    const Value* clips = root.find("clips");
    bool changed = false;
    for (Clip& c : b.clips) {
        const int state = c.sent() && clips ? StateOf(Get(*clips, c.id.c_str())) : -1;
        if (state <= static_cast<int>(State::Dropped) || static_cast<State>(state) == c.state) continue;
        c.state = static_cast<State>(state);
        changed = true;
    }
    if (const Value* uses = root.find("uses"); clips && uses && uses->type == Value::Type::Object) for (Clip& c : b.clips) {
        if (!clips->find(c.id)) continue; // not asked about
        if (std::vector<std::string> made = Texts(uses->find(c.id), 60); made != c.lessons) { c.lessons = std::move(made); changed = true; }
    }
    if (const Value* l = root.find("lessons"); clips && l && l->type == Value::Type::Array)
        if (std::vector<std::string> made = Texts(l, 60); made != b.lessons) { b.lessons = std::move(made); changed = true; }
    // A clip about to leave with a nickname: the server does not know that one yet.
    const bool leaving = std::any_of(b.clips.begin(), b.clips.end(), [](const Clip& c) { return c.cited && c.state == State::Queued; });
    if (const Value* n = root.find("nick"); clips && n && n->type == Value::Type::Object && !leaving) {
        auto text = [&](const char* key) { return Text::Clean(Get(*n, key), kNickLetters); };
        const std::string name = text("name"), shown = text("shown"), no = text("refused"), why = text("why");
        b.nickLeft = n->find("left") ? static_cast<int>(std::clamp(Num(*n, "left"), 0.0, 1000.0)) : -1;
        if (name != b.nick || shown != b.shown || no != b.nickNo || why != b.nickWhy) {
            b.nick = name;
            b.shown = shown;
            b.nickNo = no;
            b.nickWhy = why;
            changed = true;
        }
    }
    return changed;
}

bool ReadBoard(const std::string& body, Board& out) {
    Value root;
    if (!Parse(body, root, 512 * 1024)) return false;
    const Value *people = root.find("contributors"), *lessons = root.find("lessons");
    if (!people || people->type != Value::Type::Array) return false;
    Board b;
    for (const Value& v : people->arr) {
        Person p;
        p.nick = Text::Clean(Get(v, "nickname"), kNickLetters);
        auto count = [&](const char* key) { return static_cast<int>(std::clamp(Num(v, key), 0.0, 1e6)); };
        p.sent = count("sent");
        p.accepted = count("accepted");
        p.lessons = count("lessons");
        if (!p.nick.empty() && b.people.size() < 100) b.people.push_back(std::move(p));
    }
    if (lessons && lessons->type == Value::Type::Object)
        for (const auto& [key, names] : lessons->obj) if (b.lessons.size() < 1000) b.lessons[key] = Texts(&names, kNickLetters);
    out = std::move(b);
    return true;
}

std::string Day(int64_t now) {
    const time_t t = static_cast<time_t>(now);
    tm d{};
    gmtime_s(&d, &t);
    char out[16];
    std::strftime(out, sizeof(out), "%Y-%m-%d", &d);
    return out;
}

int SentToday(const Book& b, int64_t now) {
    const std::string today = Day(now);
    int n = 0;
    for (const Clip& c : b.clips) n += (c.state == State::Queued && !c.full()) || (c.sent() && c.state != State::Gone && c.day == today);
    return n;
}

} // namespace Share
