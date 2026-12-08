#pragma once

#include <cstddef>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace prism::utils {

enum class LogLevel {
    Trace = 0,
    Debug,
    Info,
    Warn,
    Error
};

struct LogEntry {
    std::string timestamp;
    LogLevel level = LogLevel::Info;
    std::string category;
    std::string message;
};

[[nodiscard]] std::string_view logLevelToString(LogLevel level) noexcept;
[[nodiscard]] LogLevel logLevelFromString(std::string_view text) noexcept;

class Logger {
public:
    static Logger& instance();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void setMinLevel(LogLevel level) noexcept;
    [[nodiscard]] LogLevel minLevel() const noexcept;

    void setConsoleEnabled(bool enabled) noexcept;
    bool setLogFile(const std::filesystem::path& filePath);
    void closeLogFile();

    void log(LogLevel level, std::string_view category, std::string_view message);

    template <typename... Args>
    void logf(LogLevel level, std::string_view category, std::format_string<Args...> fmt, Args&&... args) {
        if (static_cast<int>(level) < static_cast<int>(minLevel())) {
            return;
        }
        log(level, category, std::format(fmt, std::forward<Args>(args)...));
    }

    [[nodiscard]] std::vector<LogEntry> entries() const;
    void clearEntries();

private:
    Logger() = default;
    ~Logger();

    static std::string currentTimestamp();

    mutable std::mutex mutex_;
    LogLevel minLevel_ = LogLevel::Debug;
    bool consoleEnabled_ = true;
    std::size_t maxEntries_ = 1000;
    std::deque<LogEntry> entries_;
    std::ofstream fileStream_;
};

}  // namespace prism::utils

#define PRISM_LOG_TRACE(category, ...) \
    ::prism::utils::Logger::instance().logf(::prism::utils::LogLevel::Trace, (category), __VA_ARGS__)
#define PRISM_LOG_DEBUG(category, ...) \
    ::prism::utils::Logger::instance().logf(::prism::utils::LogLevel::Debug, (category), __VA_ARGS__)
#define PRISM_LOG_INFO(category, ...) \
    ::prism::utils::Logger::instance().logf(::prism::utils::LogLevel::Info, (category), __VA_ARGS__)
#define PRISM_LOG_WARN(category, ...) \
    ::prism::utils::Logger::instance().logf(::prism::utils::LogLevel::Warn, (category), __VA_ARGS__)
#define PRISM_LOG_ERROR(category, ...) \
    ::prism::utils::Logger::instance().logf(::prism::utils::LogLevel::Error, (category), __VA_ARGS__)
