#pragma once
// One request at a time to one address, on a thread of its own. No cookies, no redirection, small answers only.

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Web {
public:
    struct Ask {
        std::wstring host, path, verb = L"GET", headers; // headers: "Name: value\r\n" each
        std::string body;
        bool secure = true;
        unsigned short port = 0; // 0: the usual one
    };
    struct Reply { int status = 0, wait = 0; std::string body; }; // status 0: no answer; wait: Retry-After, in seconds

    ~Web() { stop(); }
    bool ask(Ask what);     // false: already asking
    bool take(Reply& out);  // once, when it is over
    bool busy() const { return busy_; }
    void stop();            // before the plugin goes away

private:
    void run(const Ask& what);
    bool keep(void* handle); // so that stop() can close it
    std::thread thread_;
    std::mutex mutex_;
    std::vector<void*> handles_; // guarded by mutex_
    Reply got_;                  // guarded by mutex_
    std::atomic<bool> busy_{ false }, ready_{ false }, stopping_{ false };
};
