#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

#include "Web.h"

namespace {
constexpr size_t kMostBytes = 64 * 1024;
constexpr int kTimeout = 5000, kAnswer = 25000; // ms; the server takes at most 20 s to receive a clip
}

bool Web::ask(Ask what) {
    if (busy_ || ready_ || stopping_) return false;
    if (thread_.joinable()) thread_.join(); // over
    busy_ = true;
    thread_ = std::thread([this, what = std::move(what)] { run(what); });
    return true;
}

bool Web::take(Reply& out) {
    if (!ready_) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    out = std::move(got_);
    got_ = {};
    ready_ = false;
    return true;
}

void Web::stop() {
    stopping_ = true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = handles_.rbegin(); it != handles_.rend(); ++it) WinHttpCloseHandle(*it); // what it is waiting for ends at once
        handles_.clear();
    }
    if (thread_.joinable()) thread_.join();
}

bool Web::keep(void* handle) {
    if (!handle) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) { WinHttpCloseHandle(handle); return false; }
    handles_.push_back(handle);
    return true;
}

void Web::run(const Ask& what) {
    Reply reply;
    const bool ok = [&] {
        const HINTERNET session = WinHttpOpen(L"TitanTrainer", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!keep(session)) return false;
        WinHttpSetTimeouts(session, kTimeout, kTimeout, kAnswer, kAnswer);
        const HINTERNET server = WinHttpConnect(session, what.host.c_str(), what.port ? what.port : what.secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT, 0);
        if (!keep(server)) return false;
        const HINTERNET request = WinHttpOpenRequest(server, what.verb.c_str(), what.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, what.secure ? WINHTTP_FLAG_SECURE : 0);
        if (!keep(request)) return false;
        DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION; // this address and no other
        WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
        const DWORD size = static_cast<DWORD>(what.body.size());
        if (!WinHttpSendRequest(request, what.headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : what.headers.c_str(), static_cast<DWORD>(what.headers.size()),
                                size ? const_cast<char*>(what.body.data()) : WINHTTP_NO_REQUEST_DATA, size, size, 0) || !WinHttpReceiveResponse(request, nullptr)) return false;
        auto number = [request](DWORD which) {
            DWORD v = 0, n = sizeof(v);
            return WinHttpQueryHeaders(request, which | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &v, &n, WINHTTP_NO_HEADER_INDEX) ? static_cast<int>(v) : 0;
        };
        reply.status = number(WINHTTP_QUERY_STATUS_CODE);
        reply.wait = number(WINHTTP_QUERY_RETRY_AFTER);
        char part[4096];
        for (DWORD n = 0; !stopping_;) {
            if (!WinHttpReadData(request, part, sizeof(part), &n)) return false;
            if (!n) return true;
            reply.body.append(part, n);
            if (reply.body.size() > kMostBytes) return false;
        }
        return false;
    }();
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = handles_.rbegin(); it != handles_.rend(); ++it) WinHttpCloseHandle(*it);
    handles_.clear();
    got_ = ok ? std::move(reply) : Reply{};
    ready_ = true;
    busy_ = false;
}
