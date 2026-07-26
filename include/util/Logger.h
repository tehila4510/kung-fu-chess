#ifndef LOGGER_H
#define LOGGER_H

#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <unordered_map>

enum class LogLevel { Info, Warn, Error };

// Thread-safe append-only activity log. Mirrors each line to a console stream.
// tee(component) returns an ostream that logs each flushed line at Info.
class Logger {
    struct TeeStream;

    mutable std::mutex mutex_;
    mutable std::ofstream file_;
    std::unordered_map<std::string, std::unique_ptr<TeeStream>> tees_;

    static const char* levelText(LogLevel level);
    static std::string nowTimestamp();
    void writeLine(LogLevel level, const std::string& component,
                   const std::string& message, std::ostream& console) const;

public:
    explicit Logger(const std::string& path);
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void log(LogLevel level, const std::string& component,
             const std::string& message,
             std::ostream& console = std::cout) const;
    std::ostream& tee(const std::string& component);
};

#endif
