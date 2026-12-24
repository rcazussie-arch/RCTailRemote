#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tv {

class AccessLog {
public:
    static constexpr size_t kDefaultMaxBytes = 1048576u;
    static constexpr uint64_t kDefaultRepeatIntervalMs = 60000u;
    static constexpr size_t kMaxRepeatKeys = 64u;

    using Field = std::pair<std::string_view, std::string_view>;

    explicit AccessLog(std::wstring path = defaultPath(),
                       size_t maxBytes = kDefaultMaxBytes,
                       uint64_t repeatIntervalMs = kDefaultRepeatIntervalMs);
    ~AccessLog();

    AccessLog(const AccessLog&) = delete;
    AccessLog& operator=(const AccessLog&) = delete;

    static std::wstring defaultPath();
    static AccessLog& shared();
    static constexpr size_t kMaxReadBytes = 32u * 1024 * 1024;
    static bool readServiceLog(size_t count, std::string& text);

    const std::wstring& path() const;

    void record(std::string_view event, std::initializer_list<Field> fields = {});
    void recordRepeating(std::string_view event,
                         std::initializer_list<Field> fields = {},
                         std::initializer_list<std::string_view> ignoring = {});

    void flush(bool writingRepeats = false);
    std::vector<std::string> tail(size_t count);
    bool ensureFileExists();

    static std::string formatLine(std::string_view timestampIso,
                                  std::string_view event,
                                  const std::vector<std::pair<std::string, std::string>>& fields);
    static std::string currentTimestampIso();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tv
