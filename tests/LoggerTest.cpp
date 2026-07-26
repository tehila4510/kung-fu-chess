#include "doctest.h"

#include "util/Logger.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::filesystem::path tempLogDir() {
    const auto dir = std::filesystem::temp_directory_path() / "kfc_logger_tests";
    std::filesystem::remove_all(dir);
    return dir;
}

std::string readFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

int countLines(const std::string& text) {
    int count = 0;
    for (char ch : text) {
        if (ch == '\n') {
            ++count;
        }
    }
    return count;
}

bool everyLineWellFormed(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) {
            continue;
        }
        // [timestamp] [LEVEL] [component] message
        if (line.size() < 30 || line.front() != '[') {
            return false;
        }
        if (line.find("] [") == std::string::npos) {
            return false;
        }
        if (line.find("[INFO]") == std::string::npos &&
            line.find("[WARN]") == std::string::npos &&
            line.find("[ERROR]") == std::string::npos) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("Logger creates parent directory and log file") {
    const auto dir = tempLogDir();
    const auto path = dir / "nested" / "server.log";
    CHECK_FALSE(std::filesystem::exists(path));

    {
        Logger logger(path.string());
        logger.log(LogLevel::Info, "Server", "hello");
    }

    CHECK(std::filesystem::exists(path));
    const std::string body = readFile(path);
    CHECK(body.find("=== session start ===") != std::string::npos);
    CHECK(body.find("[INFO] [Server] hello") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Logger appends across sessions with separator") {
    const auto dir = tempLogDir();
    const auto path = dir / "server.log";

    {
        Logger first(path.string());
        first.log(LogLevel::Info, "Server", "run-one");
    }
    {
        Logger second(path.string());
        second.log(LogLevel::Info, "Server", "run-two");
    }

    const std::string body = readFile(path);
    const std::string sep = "=== session start ===";
    const auto firstSep = body.find(sep);
    const auto secondSep = body.find(sep, firstSep + sep.size());
    CHECK(firstSep != std::string::npos);
    CHECK(secondSep != std::string::npos);
    CHECK(body.find("run-one") != std::string::npos);
    CHECK(body.find("run-two") != std::string::npos);
    CHECK(body.find("run-one") < body.find("run-two"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Logger levels render INFO WARN ERROR and mirror console") {
    const auto dir = tempLogDir();
    const auto path = dir / "levels.log";
    std::ostringstream console;

    {
        Logger logger(path.string());
        // Consume ctor session line from cout; re-log levels to our stream.
        logger.log(LogLevel::Info, "Auth", "ok path", console);
        logger.log(LogLevel::Warn, "Auth", "bad_password", console);
        logger.log(LogLevel::Error, "Send", "send failed", console);
    }

    const std::string fileBody = readFile(path);
    const std::string out = console.str();
    CHECK(fileBody.find("[WARN] [Auth] bad_password") != std::string::npos);
    CHECK(fileBody.find("[ERROR] [Send] send failed") != std::string::npos);
    CHECK(out.find("[WARN] [Auth] bad_password") != std::string::npos);
    CHECK(out.find("[ERROR] [Send] send failed") != std::string::npos);
    CHECK(out.find("[INFO] [Auth] ok path") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Logger mutex keeps concurrent lines intact") {
    const auto dir = tempLogDir();
    const auto path = dir / "concurrent.log";
    constexpr int kThreads = 4;
    constexpr int kPerThread = 50;

    {
        Logger logger(path.string());
        std::ostringstream sink;
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&logger, &sink, t]() {
                for (int i = 0; i < kPerThread; ++i) {
                    logger.log(LogLevel::Info, "Hammer",
                               "t" + std::to_string(t) + "-" +
                                   std::to_string(i),
                               sink);
                }
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
    }

    const std::string body = readFile(path);
    CHECK(everyLineWellFormed(body));
    // session start + kThreads * kPerThread activity lines
    CHECK(countLines(body) >= 1 + kThreads * kPerThread);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Logger flush-per-write is readable before destructor") {
    const auto dir = tempLogDir();
    const auto path = dir / "flush.log";
    std::string body;
    {
        Logger logger(path.string());
        logger.log(LogLevel::Error, "Server", "about to crash");
        // Read while still open — proves flush, not destroy-time write.
        body = readFile(path);
    }
    CHECK(body.find("[ERROR] [Server] about to crash") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("separate Logger instances do not cross-contaminate files") {
    const auto dir = tempLogDir();
    const auto serverPath = dir / "server.log";
    const auto clientPath = dir / "client.log";

    {
        Logger server(serverPath.string());
        Logger client(clientPath.string());
        server.log(LogLevel::Info, "Match", "server-only-event");
        client.log(LogLevel::Info, "Auth", "client-only-event");
    }

    const std::string serverBody = readFile(serverPath);
    const std::string clientBody = readFile(clientPath);
    CHECK(serverBody.find("server-only-event") != std::string::npos);
    CHECK(serverBody.find("client-only-event") == std::string::npos);
    CHECK(clientBody.find("client-only-event") != std::string::npos);
    CHECK(clientBody.find("server-only-event") == std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Logger tee writes Info lines for bus-style output") {
    const auto dir = tempLogDir();
    const auto path = dir / "tee.log";
    {
        Logger logger(path.string());
        logger.tee("MoveLog") << "[move-log] MoveMade\n";
    }
    const std::string body = readFile(path);
    CHECK(body.find("[INFO] [MoveLog] [move-log] MoveMade") != std::string::npos);
    std::filesystem::remove_all(dir);
}
