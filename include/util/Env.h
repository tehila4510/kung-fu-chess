#ifndef ENV_H
#define ENV_H

#include <cstdint>
#include <string>

// Thin getenv wrappers with fallbacks. Call loadDotEnv() once at process start
// so a root `.env` file can populate the process environment.
bool loadDotEnv(const std::string& path = ".env");

std::string envOr(const char* key, const char* fallback);
int envOrInt(const char* key, int fallback);
std::uint16_t envOrUint16(const char* key, std::uint16_t fallback);

// Users DB (PostgreSQL Master). Fallback when USERS_DATABASE_URL unset.
constexpr const char* kDefaultUsersDatabaseUrl =
    "postgresql://localhost:5432/kungfu_users";
std::string usersDatabaseUrl();

#endif
