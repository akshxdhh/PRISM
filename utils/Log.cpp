#include "utils/Log.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace prism::utils {

std::string_view logLevelToString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace:
            return "TRACE";
        case LogLevel::Debug:
            return "DEBUG";
        case LogLevel::Info:
            return "INFO";
        case LogLevel::Warn:
            return "WARN";
        case LogLevel::Error:
            return "ERROR";
    }
    return "INFO";
}

LogLevel logLevelFromString(std::string_view text) noexcept {
    if (text == "TRACE" || text == "trace") return LogLevel::Trace;
    if (text == "DEBUG" || text == "debug") return LogLevel::Debug;
    if (text == "INFO" || text == "info") return LogLevel::Info;
    if (text == "WARN" || text == "warn" || text == "WARNING" || text == "warning") return LogLevel::Warn;
    if (text == "ERROR" || text == "error") return LogLevel::Error;
    return LogLevel::Info;
}

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

Logger::~Logger() {
    closeLogFile();
}

void Logger::setMinLevel(LogLevel level) noexcept {
    std::scoped_lock lock(mutex_);
    minLevel_ = level;
}

LogLevel Logger::minLevel() const noexcept {
    std::scoped_lock lock(mutex_);
    return minLevel_;
}

void Logger::setConsoleEnabled(bool enabled) noexcept {
    std::scoped_lock lock(mutex_);
    consoleEnabled_ = enabled;
}

bool Logger::setLogFile(const std::filesystem::path& filePath) {
    std::scoped_lock lock(mutex_);
    if (fileStream_.is_open()) {
        fileStream_.close();
    }
    std::error_code ec;
    if (filePath.has_parent_path()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
    }
    fileStream_.open(filePath, std::ios::out | std::ios::app);
    return fileStream_.is_open();
}

void Logger::closeLogFile() {
    std::scoped_lock lock(mutex_);
    if (fileStream_.is_open()) {
        fileStream_.flush();
        fileStream_.close();
    }
}

void Logger::log(LogLevel level, std::string_view category, std::string_view message) {
    std::scoped_lock lock(mutex_);
    if (static_cast<int>(level) < static_cast<int>(minLevel_)) {
        return;
    }

    LogEntry entry{
        .timestamp = currentTimestamp(),
        .level = level,
        .category = std::string(category),
        .message = std::string(message),
    };

    const std::string formatted = std::format(
        "[{}] [{}] [{}] {}",
        entry.timestamp,
        logLevelToString(entry.level),
        entry.category,
        entry.message
    );

    if (consoleEnabled_) {
        std::ostream& out = (level == LogLevel::Error || level == LogLevel::Warn) ? std::cerr : std::cout;
        out << formatted << '\n';
        out.flush();
    }

    if (fileStream_.is_open()) {
        fileStream_ << formatted << '\n';
        fileStream_.flush();
    }

    entries_.push_back(std::move(entry));
    while (entries_.size() > maxEntries_) {
        entries_.pop_front();
    }
}

std::vector<LogEntry> Logger::entries() const {
    std::scoped_lock lock(mutex_);
    return {entries_.begin(), entries_.end()};
}

void Logger::clearEntries() {
    std::scoped_lock lock(mutex_);
    entries_.clear();
}

std::string Logger::currentTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto timeT = std::chrono::system_clock::to_time_t(now);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

    std::tm localTm{};
#ifdef _WIN32
    localtime_s(&localTm, &timeT);
#else
    localtime_r(&timeT, &localTm);
#endif

    std::ostringstream oss;
    oss << std::put_time(&localTm, "%H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << millis.count();
    return oss.str();
}

}  // namespace prism::utils
