#include "util/Logger.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

class LogTeeBuf : public std::streambuf {
    Logger* logger_ = nullptr;
    std::string component_;
    std::string line_;

    void flushLine() {
        if (logger_ == nullptr) {
            line_.clear();
            return;
        }
        if (!line_.empty() && line_.back() == '\r') {
            line_.pop_back();
        }
        if (!line_.empty()) {
            logger_->log(LogLevel::Info, component_, line_);
        }
        line_.clear();
    }

public:
    LogTeeBuf(Logger* logger, std::string component)
        : logger_(logger), component_(std::move(component)) {}

    int overflow(int ch) override {
        if (ch == traits_type::eof()) {
            flushLine();
            return traits_type::not_eof(ch);
        }
        if (ch == '\n') {
            flushLine();
            return ch;
        }
        line_.push_back(static_cast<char>(ch));
        return ch;
    }

    int sync() override {
        flushLine();
        return 0;
    }
};

class LogTeeStream : public std::ostream {
    LogTeeBuf buf_;

public:
    LogTeeStream(Logger* logger, std::string component)
        : std::ostream(nullptr), buf_(logger, std::move(component)) {
        rdbuf(&buf_);
    }
};

}  // namespace

struct Logger::TeeStream {
    LogTeeStream stream;

    TeeStream(Logger* logger, std::string component)
        : stream(logger, std::move(component)) {}
};

const char* Logger::levelText(LogLevel level) {
    switch (level) {
        case LogLevel::Info:
            return "INFO";
        case LogLevel::Warn:
            return "WARN";
        case LogLevel::Error:
            return "ERROR";
    }
    return "INFO";
}

std::string Logger::nowTimestamp() {
    using clock = std::chrono::system_clock;
    const std::time_t t = clock::to_time_t(clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    std::ostringstream oss;
    oss << std::put_time(&local, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

void Logger::writeLine(LogLevel level, const std::string& component,
                       const std::string& message,
                       std::ostream& console) const {
    std::ostringstream oss;
    oss << '[' << nowTimestamp() << "] [" << levelText(level) << "] ["
        << component << "] " << message << '\n';
    const std::string line = oss.str();
    if (file_.is_open()) {
        file_ << line;
        file_.flush();
    }
    console << line;
    console.flush();
}

Logger::Logger(const std::string& path) {
    const std::filesystem::path filePath(path);
    if (filePath.has_parent_path()) {
        std::filesystem::create_directories(filePath.parent_path());
    }

    file_.open(path, std::ios::out | std::ios::app);
    if (!file_.is_open()) {
        throw std::runtime_error("Logger: failed to open " + path);
    }

    writeLine(LogLevel::Info, "Logger", "=== session start ===", std::cout);
}

Logger::~Logger() {
    tees_.clear();
    if (file_.is_open()) {
        file_.close();
    }
}

void Logger::log(LogLevel level, const std::string& component,
                 const std::string& message, std::ostream& console) const {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLine(level, component, message, console);
}

std::ostream& Logger::tee(const std::string& component) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tees_.find(component);
    if (it == tees_.end()) {
        auto stream = std::make_unique<TeeStream>(this, component);
        it = tees_.emplace(component, std::move(stream)).first;
    }
    return it->second->stream;
}
