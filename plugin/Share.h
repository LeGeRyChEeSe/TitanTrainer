#pragma once
// What the plugin remembers about the clips it shared, and how it talks to the server (tools/server/README.md).
// No game here: tested by tools/recordings/share_test.cpp.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Share {

constexpr int kTerms = 1;       // the terms this version shows; the server refuses others
constexpr int kPerDay = 5, kNickLetters = 32, kNoteLetters = 200; // the server takes 300
constexpr size_t kMostClips = 500, kMostAsked = 100; // asked about at once

// docs/share.json on the website: whether sharing is open, and where. The server can move without a new version.
struct Door { bool open = false; std::string host; };
bool ReadDoor(const std::string& json, Door& out);

// The first three are not sent. Dropped: the player changed their mind after a try without an answer, so it may have
// arrived: the server is asked to delete it.
enum class State { Queued, Failed, Dropped, Waiting, Review, Accepted, Used, Refused, Gone };
struct Clip {
    std::string take;              // file name of the recording, to know that it was shared
    std::string id, token;         // made here before it leaves; the token is what allows the player to delete the clip
    std::string name, note, day;   // day: UTC, as counted by the server
    int difficulty = 0;
    float seconds = 0;
    bool cited = false;            // with the player's nickname
    State state = State::Queued;
    std::string problem;           // the server's word for why it is not sent yet, or never will be. "": nothing yet
    int64_t retryAt = 0;           // UTC seconds
    int tries = 0;
    std::vector<std::string> lessons; // made from this one
    bool maybe = false;            // a try got no answer: it may have arrived

    bool full() const { return problem.rfind("quota_", 0) == 0; } // waits for a place
    bool sent() const { return state >= State::Waiting; }
    bool kept() const { return state == State::Accepted || state == State::Used; } // can no longer be deleted
};
struct Book {
    std::string install;           // random, made for the first clip
    std::string nick;              // the one asked for; shown: the one all players see, checked by the developer
    std::string shown;
    std::string nickNo;            // the last one that could not be: see nickWhy
    std::string nickWhy;           // "taken", "limit" or "checked"
    int nickLeft = -1;             // changes still possible today, -1: not known; not saved
    int terms = 0;                 // those the player agreed to
    std::vector<Clip> clips;       // the latest first
    std::vector<std::string> lessons; // made from these clips
};
std::string WriteBook(const Book& b);
bool ReadBook(const std::string& json, Book& out); // never trusts the file

std::string Random(int bytes);                     // in hex; "" if Windows cannot give random numbers
std::string IdOf(const std::string& token);        // as the server does: known before the clip leaves
std::string Info(const Book& b, const Clip& c, bool epic, const std::string& language); // the X-TT-Info header
std::string Asked(const Book& b);                  // body of a status request, "" when there is nothing to ask

// The answers, applied to the clip. now: UTC seconds.
void Sent(Clip& c, int status, int wait, const std::string& body, int64_t now);
int64_t Again(int tries);                          // seconds before the next try
std::string Named(const std::string& nick);        // body of a request to change the nickname
enum class Renamed { Yes, Taken, Limit, Gone, NotNow };   // Gone: this clip is no longer there to ask with
Renamed WasRenamed(int status, const std::string& body);
enum class Deleted { Yes, Kept, NotNow };
Deleted WasDeleted(int status, const std::string& body);
bool ReadStatus(Book& b, const std::string& body);  // true when something changed

// Those who agreed to be named, best first, and who helped each lesson.
struct Person { std::string nick; int sent = 0, accepted = 0, lessons = 0; };
struct Board { std::vector<Person> people; std::map<std::string, std::vector<std::string>> lessons; };
bool ReadBoard(const std::string& body, Board& out);

std::string Day(int64_t now);
int SentToday(const Book& b, int64_t now);          // those that take a place of the day, also the ones about to leave

} // namespace Share
