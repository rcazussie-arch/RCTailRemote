#include "AccessLog.h"
#include "HttpClient.h"
#include "SettingsStore.h"
#include "WinFs.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include "DriverShellSync.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace tv {
namespace {

bool isRunningAsSystemAccount() {
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID sysSid = nullptr;
    if (!AllocateAndInitializeSid(&ntAuth, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sysSid))
        return false;
    BOOL isMember = FALSE;
    CheckTokenMembership(nullptr, sysSid, &isMember);
    FreeSid(sysSid);
    return isMember != FALSE;
}

std::wstring knownLogsPath(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    if (FAILED(getKnownFolderPath(id, nullptr, &p)) || !p) return {};
    std::wstring base(p);
    CoTaskMemFree(p);
    return fs::join(fs::join(fs::join(base, L"RCTailRemote"), L"Logs"), L"access.log");
}

void restrictPathToOwnerAndAdmins(const std::wstring& path) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    DWORD sz = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &sz);
    std::vector<BYTE> userBuf(sz);
    PSID ownerSid = nullptr;
    if (sz > 0 && GetTokenInformation(token, TokenUser, userBuf.data(), sz, &sz)) {
        ownerSid = reinterpret_cast<const TOKEN_USER*>(userBuf.data())->User.Sid;
    }

    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID sysSid = nullptr;
    PSID adminSid = nullptr;
    AllocateAndInitializeSid(&ntAuth, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sysSid);
    AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                             0, 0, 0, 0, 0, 0, &adminSid);

    EXPLICIT_ACCESSW ea[3]{};
    DWORD count = 0;
    auto addSid = [&](PSID sid) {
        if (!sid || !IsValidSid(sid)) return;
        for (DWORD i = 0; i < count; ++i) {
            if (EqualSid(ea[i].Trustee.ptstrName, sid)) return;
        }
        ea[count].grfAccessPermissions = GENERIC_ALL;
        ea[count].grfAccessMode = SET_ACCESS;
        ea[count].grfInheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
        ea[count].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea[count].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
        ea[count].Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
        ++count;
    };
    addSid(ownerSid);
    addSid(sysSid);
    addSid(adminSid);

    PACL dacl = nullptr;
    if (count > 0 && SetEntriesInAclW(count, ea, nullptr, &dacl) == ERROR_SUCCESS && dacl) {
        SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, dacl, nullptr);
        LocalFree(dacl);
    }
    if (sysSid) FreeSid(sysSid);
    if (adminSid) FreeSid(adminSid);
    CloseHandle(token);
}

std::string cleanUtf8(std::string_view text, size_t maxScalars) {
    std::string out;
    out.reserve(std::min(text.size(), maxScalars * 2));
    size_t i = 0;
    size_t scalars = 0;
    while (i < text.size() && scalars < maxScalars) {
        const unsigned char b = static_cast<unsigned char>(text[i]);
        if (b < 0x80u) {
            if (b < 0x20u || b == 0x7Fu) {
                out.push_back('?');
            } else {
                out.push_back(static_cast<char>(b));
            }
            ++i;
            ++scalars;
            continue;
        }
        // UTF-8 C1 control characters U+0080..U+009F: 0xC2 0x80..0x9F
        if (b == 0xC2u && i + 1 < text.size()) {
            const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
            if (b1 >= 0x80u && b1 <= 0x9Fu) {
                out.push_back('?');
                i += 2;
                ++scalars;
                continue;
            }
        }
        // UTF-8 Line/Paragraph Separator U+2028/U+2029: 0xE2 0x80 0xA8..0xA9
        if (b == 0xE2u && i + 2 < text.size() &&
            static_cast<unsigned char>(text[i + 1]) == 0x80u &&
            (static_cast<unsigned char>(text[i + 2]) == 0xA8u ||
             static_cast<unsigned char>(text[i + 2]) == 0xA9u)) {
            out.push_back('?');
            i += 3;
            ++scalars;
            continue;
        }
        // Determine UTF-8 sequence length
        size_t seqLen = 1;
        if ((b & 0xE0u) == 0xC0u) seqLen = 2;
        else if ((b & 0xF0u) == 0xE0u) seqLen = 3;
        else if ((b & 0xF8u) == 0xF0u) seqLen = 4;
        if (i + seqLen > text.size()) {
            out.push_back('?');
            break;
        }
        out.append(text.data() + i, seqLen);
        i += seqLen;
        ++scalars;
    }
    return out;
}

std::string quoteValue(const std::string& val) {
    bool needsQuote = false;
    for (char c : val) {
        if (c == ' ' || c == '"' || c == '=') {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) return val;
    std::string out;
    out.reserve(val.size() + 2);
    out.push_back('"');
    for (char c : val) {
        out.push_back(c == '"' ? '\'' : c);
    }
    out.push_back('"');
    return out;
}

std::wstring parentDir(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? std::wstring{} : path.substr(0, pos);
}

std::wstring fileNameOf(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

bool readFileContent(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        CloseHandle(h);
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 32LL * 1024 * 1024) {
        CloseHandle(h);
        return sz.QuadPart == 0;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t total = 0;
    while (total < out.size()) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - total, 65536u));
        if (!ReadFile(h, out.data() + total, want, &got, nullptr) || got == 0) break;
        total += got;
    }
    CloseHandle(h);
    out.resize(total);
    return true;
}

std::wstring makeArchivePath(const std::wstring& basePath) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[32]{};
    swprintf_s(stamp, L"%04u%02u%02u-%02u%02u%02u-%03u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::wstring base = basePath + L"." + stamp;
    std::wstring cand = base;
    for (int attempt = 1; fs::exists(cand) && attempt < 10000; ++attempt) {
        wchar_t suffix[16]{};
        swprintf_s(suffix, L"-%04d", attempt);
        cand = base + suffix;
    }
    return cand;
}

std::vector<std::wstring> listArchives(const std::wstring& logPath) {
    std::wstring dir = parentDir(logPath);
    std::wstring prefix = fileNameOf(logPath) + L".";
    std::vector<std::wstring> names;
    if (dir.empty()) return names;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(fs::join(dir, prefix + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) continue;
        std::wstring name(fd.cFileName);
        if (name.rfind(prefix, 0) == 0) {
            names.push_back(std::move(name));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end());
    std::vector<std::wstring> out;
    out.reserve(names.size());
    for (const auto& n : names) out.push_back(fs::join(dir, n));
    return out;
}

} // namespace

struct AccessLog::Impl {
    struct RepeatEntry {
        std::string key;
        std::string event;
        std::vector<std::pair<std::string, std::string>> fields;
        uint64_t suppressed = 0;
        uint64_t nextFlushAtMs = 0;
    };

    std::wstring path;
    size_t maxBytes;
    uint64_t repeatIntervalMs;
    std::mutex mu;
    std::condition_variable cv;
    std::condition_variable flushedCv;
    bool stopping = false;
    bool writing = false;
    bool dirSecured = false;
    std::vector<std::string> pendingLines;
    std::vector<RepeatEntry> repeats;
    std::thread worker;

    Impl(std::wstring p, size_t maxB, uint64_t repMs)
        : path(std::move(p)),
          maxBytes(maxB > 0 ? maxB : kDefaultMaxBytes),
          repeatIntervalMs(repMs > 0 ? repMs : kDefaultRepeatIntervalMs) {
        worker = std::thread([this] { runWorker(); });
    }

    ~Impl() {
        {
            std::lock_guard lock(mu);
            stopping = true;
            flushRepeatsLocked();
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    std::string buildRepeatLine(const RepeatEntry& entry) const {
        auto fields = entry.fields;
        fields.emplace_back("repeated", std::to_string(entry.suppressed));
        const uint64_t secs = (repeatIntervalMs + 999u) / 1000u;
        fields.emplace_back("within", std::to_string(secs > 0 ? secs : 1u) + "s");
        return AccessLog::formatLine(AccessLog::currentTimestampIso(), entry.event, fields);
    }

    void flushRepeatsLocked() {
        for (auto& r : repeats) {
            if (r.suppressed > 0) {
                pendingLines.push_back(buildRepeatLine(r));
                r.suppressed = 0;
            }
        }
        repeats.clear();
    }

    void ensureDirLocked() {
        std::wstring dir = parentDir(path);
        if (!dir.empty()) {
            const bool existed = fs::exists(dir);
            fs::createDirectories(dir);
            if (!dirSecured) {
                if (!existed) restrictPathToOwnerAndAdmins(dir);
                dirSecured = true;
            }
        }
    }

    void appendLineToDisk(const std::string& line) {
        if (path.empty()) return;
        ensureDirLocked();
        const std::string payload = line + "\n";
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        uint64_t curSize = 0;
        const bool existed = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) != FALSE;
        if (existed) {
            curSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }
        if (curSize > 0 && curSize + payload.size() > maxBytes) {
            std::wstring archive = makeArchivePath(path);
            MoveFileExW(path.c_str(), archive.c_str(), MOVEFILE_WRITE_THROUGH);
        }
        const bool creating = !fs::exists(path);
        HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA | WRITE_DAC,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            h = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(h, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
        CloseHandle(h);
        if (creating) {
            restrictPathToOwnerAndAdmins(path);
        }
    }

    void runWorker() {
        std::unique_lock lock(mu);
        for (;;) {
            const uint64_t now = GetTickCount64();
            uint64_t nextWakeMs = 0;
            for (auto it = repeats.begin(); it != repeats.end(); ) {
                if (now >= it->nextFlushAtMs) {
                    if (it->suppressed > 0) {
                        pendingLines.push_back(buildRepeatLine(*it));
                        it->suppressed = 0;
                        it->nextFlushAtMs = now + repeatIntervalMs;
                        if (nextWakeMs == 0 || it->nextFlushAtMs < nextWakeMs) nextWakeMs = it->nextFlushAtMs;
                        ++it;
                    } else {
                        it = repeats.erase(it);
                    }
                } else {
                    if (nextWakeMs == 0 || it->nextFlushAtMs < nextWakeMs) nextWakeMs = it->nextFlushAtMs;
                    ++it;
                }
            }

            if (!pendingLines.empty()) {
                std::vector<std::string> batch;
                batch.swap(pendingLines);
                writing = true;
                lock.unlock();
                for (const auto& line : batch) {
                    appendLineToDisk(line);
                }
                lock.lock();
                writing = false;
                if (pendingLines.empty()) flushedCv.notify_all();
                continue;
            }
            flushedCv.notify_all();

            if (stopping) break;

            if (nextWakeMs > 0) {
                const uint64_t cur = GetTickCount64();
                const uint64_t waitMs = (nextWakeMs > cur) ? (nextWakeMs - cur) : 1u;
                cv.wait_for(lock, std::chrono::milliseconds(waitMs), [this] {
                    return stopping || !pendingLines.empty();
                });
            } else {
                // Zero pending repeats -> zero timer wakeups while idle.
                cv.wait(lock, [this] { return stopping || !pendingLines.empty() || !repeats.empty(); });
            }
        }
    }
};

std::wstring AccessLog::defaultPath() {
    wchar_t overrideBuf[MAX_PATH * 2]{};
    const DWORD n = GetEnvironmentVariableW(L"COKACREMOTE_ACCESS_LOG_PATH", overrideBuf, ARRAYSIZE(overrideBuf));
    if (n > 0 && n < ARRAYSIZE(overrideBuf)) {
        return std::wstring(overrideBuf, n);
    }
    if (isRunningAsSystemAccount()) {
        auto p = knownLogsPath(FOLDERID_ProgramData);
        if (!p.empty()) return p;
    }
    return knownLogsPath(FOLDERID_LocalAppData);
}

AccessLog& AccessLog::shared() {
    static AccessLog instance(defaultPath());
    return instance;
}

bool AccessLog::readServiceLog(size_t count, std::string& text) {
    text.clear();
    const auto key = settings::readLocalKey();
    if (key.empty()) return false;
    std::wstring headers = std::wstring(settings::kLocalKeyHeaderW) + L": " +
                           std::wstring(key.begin(), key.end()) + L"\r\n";
    const std::wstring path = L"/api/access-log?count=" + std::to_wstring(count);
    http::RequestOptions opts;
    opts.path = path.c_str();
    opts.headers = headers.c_str();
    opts.maxBytes = kMaxReadBytes;
    auto result = http::requestDirect(L"127.0.0.1", 17581, opts);
    if (!result.transportOk || result.truncated || result.status != 200) return false;
    text = std::move(result.body);
    return true;
}

AccessLog::AccessLog(std::wstring path, size_t maxBytes, uint64_t repeatIntervalMs)
    : impl_(std::make_unique<Impl>(std::move(path), maxBytes, repeatIntervalMs)) {}

AccessLog::~AccessLog() = default;

const std::wstring& AccessLog::path() const {
    return impl_->path;
}

std::string AccessLog::currentTimestampIso() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    TIME_ZONE_INFORMATION tzi{};
    const DWORD tzId = GetTimeZoneInformation(&tzi);
    LONG biasMinutes = tzi.Bias;
    if (tzId == TIME_ZONE_ID_DAYLIGHT) biasMinutes += tzi.DaylightBias;
    else if (tzId == TIME_ZONE_ID_STANDARD) biasMinutes += tzi.StandardBias;
    // Windows Bias = UTC - Local, so ISO offset = -biasMinutes.
    const LONG offsetMinutes = -biasMinutes;
    const char sign = offsetMinutes >= 0 ? '+' : '-';
    const LONG absMin = offsetMinutes >= 0 ? offsetMinutes : -offsetMinutes;
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u%c%02ld:%02ld",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                  sign, absMin / 60, absMin % 60);
    return std::string(buf);
}

std::string AccessLog::formatLine(std::string_view timestampIso,
                                  std::string_view event,
                                  const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string out(timestampIso);
    out.push_back(' ');
    out.append(cleanUtf8(event, 40));
    for (const auto& [k, v] : fields) {
        if (v.empty()) continue;
        out.push_back(' ');
        out.append(cleanUtf8(k, 24));
        out.push_back('=');
        out.append(quoteValue(cleanUtf8(v, 200)));
    }
    return out;
}

void AccessLog::record(std::string_view event, std::initializer_list<Field> fields) {
    std::vector<std::pair<std::string, std::string>> vec;
    vec.reserve(fields.size());
    for (const auto& [k, v] : fields) {
        if (!v.empty()) vec.emplace_back(std::string(k), std::string(v));
    }
    std::string line = formatLine(currentTimestampIso(), event, vec);
    {
        std::lock_guard lock(impl_->mu);
        impl_->pendingLines.push_back(std::move(line));
    }
    impl_->cv.notify_one();
}

void AccessLog::recordRepeating(std::string_view event,
                                std::initializer_list<Field> fields,
                                std::initializer_list<std::string_view> ignoring) {
    std::vector<std::pair<std::string, std::string>> all;
    std::vector<std::pair<std::string, std::string>> counted;
    all.reserve(fields.size());
    counted.reserve(fields.size());
    for (const auto& [k, v] : fields) {
        all.emplace_back(std::string(k), std::string(v));
        bool skip = false;
        for (auto ig : ignoring) {
            if (ig == k) { skip = true; break; }
        }
        if (!skip) counted.emplace_back(std::string(k), std::string(v));
    }

    std::string ownKey(event);
    for (const auto& [k, v] : counted) {
        ownKey.push_back('\x1F');
        ownKey.append(k);
        ownKey.push_back('=');
        ownKey.append(v);
    }

    const uint64_t now = GetTickCount64();
    std::string ts = currentTimestampIso();
    {
        std::lock_guard lock(impl_->mu);
        auto findKey = [&](const std::string& key) -> Impl::RepeatEntry* {
            for (auto& r : impl_->repeats) {
                if (r.key == key) return &r;
            }
            return nullptr;
        };

        std::string key = ownKey;
        std::vector<std::pair<std::string, std::string>> kept = counted;
        if (!findKey(key) && impl_->repeats.size() >= kMaxRepeatKeys) {
            key = std::string(event);
            kept = {{"detail", "from many sources"}};
        }
        if (auto* existing = findKey(key)) {
            ++existing->suppressed;
            return;
        }
        impl_->repeats.push_back(Impl::RepeatEntry{
            std::move(key), std::string(event), std::move(kept), 0u, now + impl_->repeatIntervalMs
        });
        impl_->pendingLines.push_back(formatLine(ts, event, all));
    }
    impl_->cv.notify_one();
}

void AccessLog::flush(bool writingRepeats) {
    std::unique_lock lock(impl_->mu);
    if (writingRepeats) impl_->flushRepeatsLocked();
    if (!impl_->pendingLines.empty()) impl_->cv.notify_one();
    impl_->flushedCv.wait(lock, [this] {
        return impl_->pendingLines.empty() && !impl_->writing;
    });
}

bool AccessLog::ensureFileExists() {
    flush(false);
    std::lock_guard lock(impl_->mu);
    if (impl_->path.empty()) return false;
    impl_->ensureDirLocked();
    if (fs::exists(impl_->path)) return true;
    HANDLE h = CreateFileW(impl_->path.c_str(), FILE_APPEND_DATA | WRITE_DAC,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    restrictPathToOwnerAndAdmins(impl_->path);
    return true;
}

std::vector<std::string> AccessLog::tail(size_t count) {
    if (count == 0) return {};
    flush(false);
    std::lock_guard lock(impl_->mu);
    std::vector<std::wstring> files = listArchives(impl_->path);
    files.push_back(impl_->path);

    std::vector<std::string> collected;
    for (auto it = files.rbegin(); it != files.rend(); ++it) {
        std::string content;
        if (!readFileContent(*it, content) || content.empty()) continue;
        std::vector<std::string> fileLines;
        size_t start = 0;
        while (start < content.size()) {
            size_t nl = content.find('\n', start);
            if (nl == std::string::npos) nl = content.size();
            size_t end = nl;
            if (end > start && content[end - 1] == '\r') --end;
            if (end > start) fileLines.emplace_back(content.data() + start, end - start);
            start = nl + 1;
        }
        if (!fileLines.empty()) {
            collected.insert(collected.begin(), fileLines.begin(), fileLines.end());
            if (collected.size() >= count) break;
        }
    }
    if (collected.size() > count) {
        collected.erase(collected.begin(), collected.begin() + (collected.size() - count));
    }
    return collected;
}

} // namespace tv
