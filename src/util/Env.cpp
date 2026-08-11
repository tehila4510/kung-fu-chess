#include "util/Env.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

#ifdef _WIN32
#include <stdlib.h>
#endif

namespace {

std::string trim(std::string s) {
    while (!s.empty() &&
           std::isspace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() &&
           std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

std::string stripQuotes(std::string s) {
    if (s.size() >= 2) {
        const char a = s.front();
        const char b = s.back();
        if ((a == '"' && b == '"') || (a == '\'' && b == '\'')) {
            return s.substr(1, s.size() - 2);
        }
    }
    return s;
}

bool setEnvIfUnset(const std::string& key, const std::string& value) {
    if (std::getenv(key.c_str()) != nullptr) {
        return true;
    }
#ifdef _WIN32
    return _putenv_s(key.c_str(), value.c_str()) == 0;
#else
    return setenv(key.c_str(), value.c_str(), 0) == 0;
#endif
}

bool parseInt(const char* text, int& out) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    const long v = std::strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    if (v < std::numeric_limits<int>::min() ||
        v > std::numeric_limits<int>::max()) {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

}  // namespace

bool loadDotEnv(const std::string& path) {
    std::ifstream in(path);
    if (!in) {
        return false;
    }

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        if (line.rfind("export ", 0) == 0) {
            line = trim(line.substr(7));
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) {
            continue;
        }
        const std::string key = trim(line.substr(0, eq));
        const std::string value = stripQuotes(trim(line.substr(eq + 1)));
        if (key.empty()) {
            continue;
        }
        setEnvIfUnset(key, value);
    }
    return true;
}

std::string envOr(const char* key, const char* fallback) {
    const char* v = std::getenv(key);
    if (v == nullptr || *v == '\0') {
        return fallback != nullptr ? std::string(fallback) : std::string();
    }
    return std::string(v);
}

int envOrInt(const char* key, int fallback) {
    const char* v = std::getenv(key);
    int parsed = 0;
    if (!parseInt(v, parsed)) {
        return fallback;
    }
    return parsed;
}

std::uint16_t envOrUint16(const char* key, std::uint16_t fallback) {
    const int v = envOrInt(key, static_cast<int>(fallback));
    if (v < 0 || v > 65535) {
        return fallback;
    }
    return static_cast<std::uint16_t>(v);
}

std::string usersDatabaseUrl() {
    return envOr("USERS_DATABASE_URL", kDefaultUsersDatabaseUrl);
}

std::string redisUrl() {
    return envOr("REDIS_URL", kDefaultRedisUrl);
}

std::string containerId() {
    const char* v = std::getenv("CONTAINER_ID");
    if (v != nullptr && v[0] != '\0') {
        return std::string(v);
    }
    // Process-local fallback when CONTAINER_ID unset (not stable across restarts).
    static const std::string generated = [] {
        std::string id = "kfc-";
        static thread_local std::mt19937_64 rng{std::random_device{}()};
        std::uniform_int_distribution<std::uint64_t> dist;
        std::ostringstream oss;
        oss << std::hex << dist(rng) << dist(rng);
        id += oss.str();
        return id;
    }();
    return generated;
}

std::string authContainerId() {
    const char* v = std::getenv("AUTH_CONTAINER_ID");
    if (v != nullptr && v[0] != '\0') {
        return std::string(v);
    }
    const ServerRole role = serverRole();
    if (role == ServerRole::Auth || role == ServerRole::Monolith) {
        return containerId();
    }
    return {};
}

const char* toString(ServerRole role) {
    switch (role) {
        case ServerRole::Monolith:
            return "monolith";
        case ServerRole::Edge:
            return "edge";
        case ServerRole::Auth:
            return "auth";
    }
    return "?";
}

ServerRole serverRole() {
    const std::string raw = envOr("SERVER_ROLE", "monolith");
    static const std::unordered_map<std::string, ServerRole> byName = {
        {"monolith", ServerRole::Monolith},
        {"edge", ServerRole::Edge},
        {"auth", ServerRole::Auth},
    };
    const auto it = byName.find(raw);
    if (it == byName.end()) {
        throw std::invalid_argument(
            "SERVER_ROLE must be monolith, edge, or auth (got \"" + raw + "\")");
    }
    return it->second;
}
