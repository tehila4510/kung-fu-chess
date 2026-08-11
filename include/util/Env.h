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

// Redis (routing / matchmaking). Fallback when REDIS_URL unset.
constexpr const char* kDefaultRedisUrl = "redis://127.0.0.1:6379";
std::string redisUrl();

// Stable process id for Edge/Authoritative self-registration.
// CONTAINER_ID env if set; otherwise a generated UUID-like string (process-local).
std::string containerId();

// Authoritative container id for Edge→Auth control inbox (AUTH_CONTAINER_ID).
// Auth/monolith default to containerId() when unset; Edge requires it when split.
std::string authContainerId();

// Step 3 process role. SERVER_ROLE=monolith|edge|auth (default monolith).
// Invalid values throw std::invalid_argument.
// edge|auth require REDIS_URL; seated + control-plane use Redis Pub/Sub
// (monolith keeps LocalRoomCommandRelay + in-process rooms/matchmaking).
enum class ServerRole { Monolith, Edge, Auth };

ServerRole serverRole();
const char* toString(ServerRole role);

#endif
