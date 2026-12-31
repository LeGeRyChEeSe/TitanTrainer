// Sends the clips the player chose to share, and keeps the list of them. Game thread, unless said otherwise.
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")

#include "TitanTrainer.h"

#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using Lang::Str;
using Lang::Tr;
using Share::Clip;
using Share::State;

namespace {

#ifdef TT_TEST_SERVER // a port of this PC instead of the website and the server; scripts/package.ps1 refuses such a build
constexpr const wchar_t* kSite = L"127.0.0.1";
constexpr const char* kTest = "TitanTrainer: TEST SERVER";
constexpr unsigned short kPort = TT_TEST_SERVER;
#else
constexpr const wchar_t* kSite = L"legerycheese.github.io";
constexpr unsigned short kPort = 0;
#endif
constexpr double kDoorEvery = 900.0, kDoorAgain = 30.0, kStatusEvery = 3600.0, kStatusSeen = 60.0; // seconds

std::wstring Wide(const std::string& t) { return std::wstring(t.begin(), t.end()); } // only plain letters and digits

} // namespace

fs::path TitanTrainer::BookPath() const { return takesDir_.parent_path() / "shared.json"; }

void TitanTrainer::LoadBook() {
#ifdef TT_TEST_SERVER
    cvarManager->log(kTest);
#endif
    std::ifstream in(BookPath(), std::ios::binary);
    if (!in) return;
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    in.close();
    Share::Book b;
    if (Share::ReadBook(text, b)) {
        for (Clip& c : b.clips) c.maybe |= c.state == State::Queued; // the game may have been killed while it was leaving
        std::lock_guard<std::mutex> lock(uiMutex_);
        book_ = std::move(b);
        return;
    }
    cvarManager->log("TitanTrainer: shared.json cannot be read, it is kept as shared.bad");
    std::error_code ec;
    fs::rename(BookPath(), fs::path(BookPath()).replace_extension(".bad"), ec); // it holds what deletes the clips
}

void TitanTrainer::SaveBook() {
    std::string text;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        text = Share::WriteBook(book_);
    }
    // Beside the old one first: a crash must not lose it.
    const fs::path path = BookPath(), part = fs::path(path).concat(".part");
    std::ofstream out(part, std::ios::binary);
    out << text;
    out.close();
    std::error_code ec;
    if (out) fs::rename(part, path, ec);
    if (!out || ec) cvarManager->log("TitanTrainer: shared.json cannot be written");
}

// Any thread, with uiMutex_. The clip shared from this recording, if there is one that still counts.
const Clip* TitanTrainer::SharedOf(const fs::path& take) const {
    const std::string name = Text::Utf8(take.filename());
    for (const Clip& c : book_.clips) if (c.take == name && c.state != State::Gone && c.state != State::Failed) return &c;
    return nullptr;
}

void TitanTrainer::ShareNote(Str text, bool bad) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    shareNote_ = Tr(text);
    shareNoteBad_ = bad;
    shareNoteUntil_ = Now() + 8.0;
}

// The player agreed and pressed "send".
void TitanTrainer::ShareTake(const fs::path& take, const std::string& name, const std::string& note, const std::string& nick, int difficulty) {
    Rec::Take t;
    if (!LoadTake(take, t)) { LoadTakes(); return; }
    Clip c;
    c.take = Text::Utf8(take.filename());
    c.name = Text::Clean(name, Rec::kNameLetters);
    c.note = Text::Clean(note, Share::kNoteLetters);
    c.difficulty = difficulty;
    c.seconds = t.seconds();
    if (c.name.empty() || difficulty < 1 || difficulty > 5 || t.to - t.from > Rec::kShareTicks) return;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (SharedOf(take)) return; // a double press
        if (book_.install.empty()) book_.install = Share::Random(16);
        c.token = Share::Random(32);
        c.id = Share::IdOf(c.token);
        if (c.id.empty() || book_.install.empty()) return; // Windows gave nothing: never happens
        book_.terms = Share::kTerms;
        const std::string cited = Text::Clean(nick, Share::kNickLetters);
        c.cited = !cited.empty();
        if (c.cited) book_.nick = cited;
        std::erase_if(book_.clips, [&](const Clip& old) { return old.take == c.take; }); // gone, or never sent
        book_.clips.insert(book_.clips.begin(), std::move(c));
    }
    SaveBook();
}

// From the list: a clip that never left is only forgotten, the others are deleted from the server.
void TitanTrainer::Unshare(const std::string& id) {
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        const auto it = std::find_if(book_.clips.begin(), book_.clips.end(), [&](const Clip& c) { return c.id == id; });
        if (it == book_.clips.end() || it->kept() || it->state == State::Dropped) return;
        if (it->sent() && it->state != State::Gone) { shareDelete_ = id; return; }
        if (it->maybe || callClip_ == id) { it->state = State::Dropped; it->retryAt = it->tries = 0; }
        else book_.clips.erase(it);
    }
    SaveBook();
}

void TitanTrainer::UnshareTake(const fs::path& take) {
    std::string id;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        for (const Clip& c : book_.clips) if (c.state == State::Queued && c.take == Text::Utf8(take.filename())) id = c.id;
    }
    if (!id.empty()) Unshare(id);
}

void TitanTrainer::OpenPrivacy() {
    ShellExecuteW(nullptr, L"open", Lang::current == 1 ? L"https://legerycheese.github.io/TitanTrainer/privacy.html?lang=fr" : L"https://legerycheese.github.io/TitanTrainer/privacy.html?lang=en", nullptr, nullptr, SW_SHOWNORMAL);
}

void TitanTrainer::NickGone() {
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        shareNickOff_ = false;
        book_.nick.clear();
        book_.shown.clear();
        book_.nickNo.clear();
        for (Clip& c : book_.clips) c.cited = false;
    }
    nextStatus_ = 0.0;
    ShareNote(Str::ShareNickGone, false);
    SaveBook();
}

// Every frame. One request at a time, never during a match, and none at all for a player who shares nothing: only
// their pages about sharing ask the website whether it is open.
void TitanTrainer::ShareFrame() {
    Web::Reply r;
    if (shareWeb_.take(r)) ShareAnswer(r);
    if (call_ != Call::None || shareWeb_.busy() || gameWrapper->IsInOnlineGame()) return;
    const double now = Now();
    const int64_t utc = std::time(nullptr);
    Web::Ask ask;
    ask.secure = !kPort;
    ask.port = kPort;
    Clip clip;
    bool queued = false, wantsDelete = false, wantsNick = false, wantsName = false, seen = false, listSeen = false, board = false;
    std::string status;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        board = now - boardSeen_ < 1.0;
        seen = board || now - shareSeen_ < 1.0;
        listSeen = now - shareListSeen_ < 1.0;
        for (auto it = book_.clips.rbegin(); it != book_.clips.rend(); ++it) { // the oldest first
            if (it->retryAt > utc) continue;
            if (!queued && it->state == State::Queued) { clip = *it; queued = true; }
            if (shareDelete_.empty() && it->state == State::Dropped) shareDelete_ = it->id;
        }
        wantsDelete = !shareDelete_.empty();
        wantsNick = shareNickOff_;
        wantsName = !nickAsk_.empty();
        if (now >= (listSeen ? std::min(nextStatus_, lastStatus_ + kStatusSeen) : nextStatus_)) status = Share::Asked(book_);
    }
    const bool work = queued || wantsDelete || wantsNick || wantsName || !status.empty();
    if (now >= nextDoor_ && (seen || work)) {
        call_ = Call::Door;
        ask.host = kSite;
        ask.path = L"/TitanTrainer/share.json";
        nextDoor_ = now + kDoorAgain;
        shareWeb_.ask(std::move(ask));
        return;
    }
    board &= now >= nextBoard_;
    if (!(work || board) || door_.host.empty()) return;
    ask.host = Wide(door_.host);
#ifdef TT_TEST_SERVER
    if (door_.host != "127.0.0.1") { ask.secure = true; ask.port = 0; } // the real server, opened by this PC only
#endif
    if (wantsDelete || wantsNick || wantsName) { // also while sharing is closed
        bool nickGone = false;
        const Call what = wantsDelete ? Call::Delete : wantsNick ? Call::Nick : Call::Rename;
        {
            std::lock_guard<std::mutex> lock(uiMutex_);
            const auto it = std::find_if(book_.clips.begin(), book_.clips.end(), [&](const Clip& c) { return wantsDelete ? c.id == shareDelete_ : (c.sent() || (c.maybe && wantsNick)) && c.state != State::Gone; }); // any clip stands for its player
            if (it == book_.clips.end()) { // nothing there to remove
                if (wantsDelete) shareDelete_.clear();
                else if (wantsNick) nickGone = true;
                else { nickAsk_.clear(); nickNote_ = Tr(Str::ShareNickFail); }
            }
            else {
                call_ = what;
                callClip_ = it->id;
                ask.verb = what == Call::Rename ? L"PUT" : L"DELETE";
                ask.path = L"/v1/recordings/" + Wide(it->id) + (wantsDelete ? L"" : L"/nickname");
                ask.headers = L"X-TT-Token: " + Wide(it->token) + L"\r\n";
                if (what == Call::Rename) { ask.headers += L"Content-Type: application/json\r\n"; ask.body = Share::Named(nickAsk_); }
            }
        }
        if (nickGone) NickGone();
        if (call_ == Call::None) return;
    } else if (queued && door_.open) {
        Rec::Take t;
        if (!LoadTake(takesDir_ / Text::Path(clip.take), t)) { // deleted by hand: nothing left to send
            Unshare(clip.id);
            return;
        }
        // Only the clip, without what the player's own list shows.
        t.samples = std::vector<Rec::Sample>(t.samples.begin() + t.from, t.samples.begin() + t.to);
        t.from = 0;
        t.to = static_cast<int>(t.samples.size());
        t.name.clear();
        t.created.clear();
        t.clip = false;
        call_ = Call::Send;
        ask.verb = L"POST";
        ask.path = L"/v1/recordings";
        ask.body = Rec::Encode(t);
        std::lock_guard<std::mutex> lock(uiMutex_);
        callClip_ = clip.id;
        ask.headers = L"Content-Type: application/octet-stream\r\nX-TT-Token: " + Wide(clip.token) + L"\r\nX-TT-Info: " + Wide(Share::Info(book_, clip, gameWrapper->IsUsingEpicVersion(), Lang::kCodes[Lang::current])) + L"\r\n";
    } else if (!status.empty()) {
        call_ = Call::Status;
        lastStatus_ = now;
        nextStatus_ = now + kStatusEvery;
        ask.verb = L"POST";
        ask.path = L"/v1/status";
        ask.headers = L"Content-Type: application/json\r\n";
        ask.body = std::move(status);
    } else if (board) { // also while sharing is closed
        call_ = Call::Board;
        nextBoard_ = now + kDoorAgain;
        ask.path = L"/v1/contributors";
    } else return;
    shareWeb_.ask(std::move(ask));
}

void TitanTrainer::ShareAnswer(const Web::Reply& r) {
    const Call call = call_;
    const std::string which = callClip_;
    bool save = false;
    if (call == Call::Door) {
        std::lock_guard<std::mutex> lock(uiMutex_);
        Share::Door d;
        const bool ok = r.status == 200 && Share::ReadDoor(r.body, d);
        if (ok) { door_ = d; nextDoor_ = Now() + kDoorEvery; }
        doorState_ = ok ? (d.open ? DoorState::Open : DoorState::Closed) : r.status == 404 ? DoorState::Closed : doorState_ == DoorState::Unknown ? DoorState::NoAnswer : doorState_.load();
    } else if (call == Call::Send) {
        std::lock_guard<std::mutex> lock(uiMutex_);
        const auto it = std::find_if(book_.clips.begin(), book_.clips.end(), [&](const Clip& c) { return c.id == which; });
        if (it != book_.clips.end() && it->state == State::Queued) { // else the player has just changed their mind
            Share::Sent(*it, r.status, r.wait, r.body, std::time(nullptr));
            cvarManager->log("TitanTrainer: clip " + (it->sent() ? "sent, number " + it->id : "not sent: " + (it->problem.empty() ? "no answer (" + std::to_string(r.status) + ")" : it->problem)));
            save = true;
            if (it->sent() && it->cited) nextStatus_ = 0.0; // the nickname may be taken
        }
    } else if (call == Call::Delete) {
        const Share::Deleted d = Share::WasDeleted(r.status, r.body);
        bool dropped = false;
        {
            std::lock_guard<std::mutex> lock(uiMutex_);
            shareDelete_.clear();
            const auto it = std::find_if(book_.clips.begin(), book_.clips.end(), [&](const Clip& c) { return c.id == which; });
            dropped = it != book_.clips.end() && it->state == State::Dropped;
            if (dropped && d == Share::Deleted::NotNow) it->retryAt = std::time(nullptr) + Share::Again(++it->tries);
            else if (it != book_.clips.end() && d == Share::Deleted::Yes) {
                const bool today = it->day == Share::Day(std::time(nullptr));
                book_.clips.erase(it);
                for (auto c = book_.clips.rbegin(); today && c != book_.clips.rend(); ++c) {
                    if (c->state != State::Queued || c->problem != "quota_install") continue;
                    c->retryAt = c->tries = 0; // a place is free: the oldest one goes
                    c->problem.clear();
                    break;
                }
            }
            else if (it != book_.clips.end() && d == Share::Deleted::Kept) it->state = State::Accepted;
        }
        if (!dropped) ShareNote(d == Share::Deleted::Yes ? Str::ShareGone : d == Share::Deleted::Kept ? Str::ShareKept : Str::ShareNotNow, d != Share::Deleted::Yes);
        save = dropped || d != Share::Deleted::NotNow;
        nextStatus_ = 0.0;
    } else if (call == Call::Nick) {
        const bool ok = r.status == 204;
        if (!ok && Share::WasDeleted(r.status, r.body) == Share::Deleted::Yes) { // this clip is no longer there: ask with the next one
            std::lock_guard<std::mutex> lock(uiMutex_);
            for (Clip& c : book_.clips) if (c.id == which) { c.maybe = false; if (c.sent()) c.state = State::Gone; }
            save = true;
        } else if (ok) NickGone();
        else {
            { std::lock_guard<std::mutex> lock(uiMutex_); shareNickOff_ = false; }
            ShareNote(Str::ShareNotNow, true);
        }
    } else if (call == Call::Rename) {
        const Share::Renamed done = Share::WasRenamed(r.status, r.body);
        if (done == Share::Renamed::Yes) ShareNote(Str::ShareNickAsked, false);
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (done == Share::Renamed::Gone) { // ask with the next clip
            for (Clip& c : book_.clips) if (c.id == which) c.state = State::Gone;
        } else {
            if (done == Share::Renamed::Yes) { book_.nick = nickAsk_; book_.nickNo.clear(); nickOpen_ = false; nextStatus_ = 0.0; }
            else nickNote_ = done == Share::Renamed::Taken ? Tr(Str::ShareNickTaken, nickAsk_) : done == Share::Renamed::Limit ? Tr(Str::ShareNickLimit) : Tr(Str::ShareNickFail);
            nickAsk_.clear();
        }
        if (done == Share::Renamed::Limit) nextStatus_ = 0.0;
        save = done == Share::Renamed::Yes || done == Share::Renamed::Gone;
    } else if (call == Call::Board) {
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (r.status == 200 && Share::ReadBoard(r.body, board_)) { boardState_ = DoorState::Open; nextBoard_ = Now() + 120.0; }
        else if (boardState_ != DoorState::Open) boardState_ = DoorState::NoAnswer;
    } else if (call == Call::Status && r.status == 200) {
        std::lock_guard<std::mutex> lock(uiMutex_);
        save = Share::ReadStatus(book_, r.body);
    }
    { std::lock_guard<std::mutex> lock(uiMutex_); call_ = Call::None; callClip_.clear(); }
    if (save) SaveBook();
}
