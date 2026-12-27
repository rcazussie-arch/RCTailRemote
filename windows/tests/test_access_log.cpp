#include "HostInternal.h"
#include "WinFs.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int g_checks = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

static std::wstring makeTempDir() {
    wchar_t tmp[MAX_PATH]{};
    DWORD n = GetTempPathW(ARRAYSIZE(tmp), tmp);
    CHECK(n > 0 && n < ARRAYSIZE(tmp));
    wchar_t dir[MAX_PATH]{};
    swprintf_s(dir, L"%sRCTailRemoteAccessLogTest-%lu-%llu", tmp, GetCurrentProcessId(), GetTickCount64());
    CHECK(tv::fs::createDirectories(dir));
    return std::wstring(dir);
}

static void removeTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(tv::fs::join(dir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..") continue;
            std::wstring p = tv::fs::join(dir, name);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) removeTree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

static void testFormattingAndSanitization() {
    std::vector<std::pair<std::string, std::string>> fields = {
        {"peer", "100.64.0.9"},
        {"host", "my pc\nforged=1"},
        {"empty", ""},
        {"quote", "a\"b"},
    };
    std::string line = tv::AccessLog::formatLine("2026-12-25T01:00:00+09:00", "login-ok", fields);
    CHECK(line.find('\n') == std::string::npos);
    CHECK(line.find('\r') == std::string::npos);
    CHECK(line.find("peer=100.64.0.9") != std::string::npos);
    CHECK(line.find("host=\"my pc?forged=1\"") != std::string::npos);
    CHECK(line.find("empty=") == std::string::npos);
    CHECK(line.find("quote=\"a'b\"") != std::string::npos);
}

static void testRotationAndTail() {
    std::wstring dir = makeTempDir();
    std::wstring logPath = tv::fs::join(dir, L"access.log");
    {
        // Small maxBytes to force multiple lossless rotations
        tv::AccessLog log(logPath, 220, 60000);
        for (int i = 0; i < 12; ++i) {
            std::string idx = std::to_string(i);
            log.record("login-ok", {{"peer", "100.64.0.1"}, {"seq", idx}});
            log.flush(false);
        }
        auto all = log.tail(50);
        CHECK(all.size() == 12u);
        CHECK(all.front().find("seq=0") != std::string::npos);
        CHECK(all.back().find("seq=11") != std::string::npos);

        auto last3 = log.tail(3);
        CHECK(last3.size() == 3u);
        CHECK(last3[0].find("seq=9") != std::string::npos);
        CHECK(last3[2].find("seq=11") != std::string::npos);
    }
    removeTree(dir);
}

static void testRepeatCountingAndFlush() {
    std::wstring dir = makeTempDir();
    std::wstring logPath = tv::fs::join(dir, L"access.log");
    {
        tv::AccessLog log(logPath, 1048576, 60000);
        log.recordRepeating("login-blocked", {{"peer", "100.64.0.7"}, {"retry-after", "2"}}, {"retry-after"});
        log.recordRepeating("login-blocked", {{"peer", "100.64.0.7"}, {"retry-after", "4"}}, {"retry-after"});
        log.recordRepeating("login-blocked", {{"peer", "100.64.0.7"}, {"retry-after", "8"}}, {"retry-after"});
        log.flush(false);
        auto beforeSummary = log.tail(10);
        CHECK(beforeSummary.size() == 1u);
        CHECK(beforeSummary[0].find("login-blocked") != std::string::npos);
        CHECK(beforeSummary[0].find("retry-after=2") != std::string::npos);

        log.flush(true);
        auto afterSummary = log.tail(10);
        CHECK(afterSummary.size() == 2u);
        CHECK(afterSummary[1].find("repeated=2") != std::string::npos);
        CHECK(afterSummary[1].find("within=60s") != std::string::npos);
    }
    removeTree(dir);
}

static void testSessionTermination() {
    using namespace tv::host_detail;
    auto dir = makeTempDir();
    {
        tv::AccessLog log(tv::fs::join(dir, L"access.log"));
        SessionMap sessions;
        sessions.emplace("pending", Active{});
        Active active{};
        active.owner = "100.64.0.1";
        active.startedAtMs = GetTickCount64() - 2400;
        sessions.emplace("one", active);
        sessions.emplace("two", active);
        auto next = endSession(sessions, sessions.begin(), &log, "expired");
        next = endSession(sessions, next, &log, "logout");
        endSession(sessions, next, &log, "password-changed");
        CHECK(sessions.empty());
        auto lines = log.tail(10);
        CHECK(lines.size() == 2);
        CHECK(lines[0].find("session-end peer=100.64.0.1 id=one duration=") != std::string::npos);
        CHECK(lines[0].find("reason=logout") != std::string::npos);
        CHECK(lines[1].find("id=two") != std::string::npos);
        CHECK(lines[1].find("reason=password-changed") != std::string::npos);
    }
    removeTree(dir);
}

int main() {
    testSessionTermination();
    testFormattingAndSanitization();
    testRotationAndTail();
    testRepeatCountingAndFlush();
    std::printf("PASS: test_access_log (%d checks)\n", g_checks);
    return 0;
}
