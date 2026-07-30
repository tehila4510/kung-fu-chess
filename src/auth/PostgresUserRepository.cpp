#include "auth/PostgresUserRepository.h"

#include <libpq-fe.h>

#include <cstdlib>
#include <stdexcept>
#include <string>

namespace {

void throwIfBad(PGconn* conn, PGresult* res, const char* what) {
    if (res == nullptr) {
        const char* msg = conn != nullptr ? PQerrorMessage(conn) : "null result";
        throw std::runtime_error(std::string(what) + ": " + msg);
    }
}

void clearAndThrow(PGconn* conn, PGresult* res, const char* what) {
    const std::string msg = PQresultErrorMessage(res);
    PQclear(res);
    if (!msg.empty()) {
        throw std::runtime_error(std::string(what) + ": " + msg);
    }
    const char* connMsg = conn != nullptr ? PQerrorMessage(conn) : "unknown";
    throw std::runtime_error(std::string(what) + ": " + connMsg);
}

void execCommandOk(PGconn* conn, const char* sql, const char* what) {
    PGresult* res = PQexec(conn, sql);
    throwIfBad(conn, res, what);
    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        clearAndThrow(conn, res, what);
    }
    PQclear(res);
}

}  // namespace

PostgresUserRepository::PostgresUserRepository(const std::string& connectionUrl)
    : url_(connectionUrl) {
    PGconn* raw = PQconnectdb(connectionUrl.c_str());
    conn_ = raw;
    if (raw == nullptr || PQstatus(raw) != CONNECTION_OK) {
        const std::string msg =
            raw != nullptr ? PQerrorMessage(raw) : "PQconnectdb returned null";
        if (raw != nullptr) {
            PQfinish(raw);
        }
        conn_ = nullptr;
        throw std::runtime_error("postgres connect failed: " + msg);
    }
    ensureSchema();
}

PostgresUserRepository::~PostgresUserRepository() {
    if (conn_ != nullptr) {
        PQfinish(static_cast<PGconn*>(conn_));
        conn_ = nullptr;
    }
}

void PostgresUserRepository::ensureSchema() {
    auto* conn = static_cast<PGconn*>(conn_);
    // Fresh installs: username stays PK; user_id is stable identity for Redis.
    execCommandOk(conn,
                  "CREATE TABLE IF NOT EXISTS users ("
                  "  username TEXT PRIMARY KEY NOT NULL,"
                  "  password_hash TEXT NOT NULL,"
                  "  rating INTEGER NOT NULL DEFAULT 1200,"
                  "  user_id BIGSERIAL NOT NULL"
                  ");",
                  "ensureSchema create");
    // Existing Step-1 DBs: add user_id without rewriting the table.
    execCommandOk(conn,
                  "ALTER TABLE users ADD COLUMN IF NOT EXISTS user_id BIGSERIAL;",
                  "ensureSchema alter user_id");
    execCommandOk(conn,
                  "CREATE UNIQUE INDEX IF NOT EXISTS users_user_id_uidx "
                  "ON users (user_id);",
                  "ensureSchema user_id index");
}

bool PostgresUserRepository::findByUsername(const std::string& username,
                                            std::string& outHash,
                                            int& outRating,
                                            std::int64_t& outUserId) const {
    auto* conn = static_cast<PGconn*>(conn_);
    const char* sql =
        "SELECT password_hash, rating, user_id FROM users WHERE username = $1;";
    const char* values[1] = {username.c_str()};
    PGresult* res =
        PQexecParams(conn, sql, 1, nullptr, values, nullptr, nullptr, 0);
    throwIfBad(conn, res, "findByUsername");
    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        clearAndThrow(conn, res, "findByUsername");
    }

    const int rows = PQntuples(res);
    if (rows == 0) {
        PQclear(res);
        return false;
    }

    const char* hashText = PQgetvalue(res, 0, 0);
    const char* ratingText = PQgetvalue(res, 0, 1);
    const char* userIdText = PQgetvalue(res, 0, 2);
    outHash = hashText != nullptr ? hashText : "";
    outRating = ratingText != nullptr ? std::atoi(ratingText) : 0;
    outUserId = userIdText != nullptr ? std::strtoll(userIdText, nullptr, 10) : 0;
    PQclear(res);
    return true;
}

std::int64_t PostgresUserRepository::insertUser(const std::string& username,
                                                const std::string& passwordHash,
                                                int rating) {
    auto* conn = static_cast<PGconn*>(conn_);
    const char* sql =
        "INSERT INTO users (username, password_hash, rating) "
        "VALUES ($1, $2, $3) RETURNING user_id;";
    const std::string ratingStr = std::to_string(rating);
    const char* values[3] = {username.c_str(), passwordHash.c_str(),
                             ratingStr.c_str()};
    PGresult* res =
        PQexecParams(conn, sql, 3, nullptr, values, nullptr, nullptr, 0);
    throwIfBad(conn, res, "insertUser");
    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        clearAndThrow(conn, res, "insertUser");
    }
    if (PQntuples(res) != 1) {
        PQclear(res);
        throw std::runtime_error("insertUser: missing RETURNING user_id");
    }
    const char* userIdText = PQgetvalue(res, 0, 0);
    const std::int64_t userId =
        userIdText != nullptr ? std::strtoll(userIdText, nullptr, 10) : 0;
    PQclear(res);
    if (userId <= 0) {
        throw std::runtime_error("insertUser: invalid user_id");
    }
    return userId;
}

int PostgresUserRepository::getRating(const std::string& username) const {
    std::string hash;
    int rating = 0;
    std::int64_t userId = 0;
    if (!findByUsername(username, hash, rating, userId)) {
        throw std::invalid_argument("unknown user: " + username);
    }
    return rating;
}

void PostgresUserRepository::setRating(const std::string& username, int rating) {
    auto* conn = static_cast<PGconn*>(conn_);
    const char* sql = "UPDATE users SET rating = $1 WHERE username = $2;";
    const std::string ratingStr = std::to_string(rating);
    const char* values[2] = {ratingStr.c_str(), username.c_str()};
    PGresult* res =
        PQexecParams(conn, sql, 2, nullptr, values, nullptr, nullptr, 0);
    throwIfBad(conn, res, "setRating");
    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        clearAndThrow(conn, res, "setRating");
    }
    const char* affected = PQcmdTuples(res);
    PQclear(res);
    if (affected == nullptr || std::string(affected) == "0") {
        throw std::invalid_argument("unknown user: " + username);
    }
}
