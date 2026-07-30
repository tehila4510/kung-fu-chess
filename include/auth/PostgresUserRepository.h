#ifndef POSTGRES_USER_REPOSITORY_H
#define POSTGRES_USER_REPOSITORY_H

#include "auth/IUserRepository.h"

#include <string>

// PostgreSQL-backed IUserRepository. All libpq/SQL stays in the .cpp.
class PostgresUserRepository : public IUserRepository {
    void* conn_ = nullptr;  // PGconn*
    std::string url_;

    void ensureSchema();

public:
    // connectionUrl: libpq URI, e.g. postgresql://user:pass@localhost:5432/db
    explicit PostgresUserRepository(const std::string& connectionUrl);
    ~PostgresUserRepository() override;

    PostgresUserRepository(const PostgresUserRepository&) = delete;
    PostgresUserRepository& operator=(const PostgresUserRepository&) = delete;

    bool findByUsername(const std::string& username, std::string& outHash,
                        int& outRating, std::int64_t& outUserId) const override;
    std::int64_t insertUser(const std::string& username,
                            const std::string& passwordHash, int rating) override;
    int getRating(const std::string& username) const override;
    void setRating(const std::string& username, int rating) override;
};

#endif
