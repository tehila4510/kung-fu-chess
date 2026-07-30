#ifndef FAKE_USER_REPOSITORY_H
#define FAKE_USER_REPOSITORY_H

#include "auth/IUserRepository.h"

#include <cstdint>
#include <string>
#include <unordered_map>

// In-memory IUserRepository for unit tests (no SQLite / Postgres).
class FakeUserRepository : public IUserRepository {
    struct Row {
        std::string passwordHash;
        int rating = 0;
        std::int64_t userId = 0;
    };

    std::unordered_map<std::string, Row> users_;
    std::int64_t nextUserId_ = 1;

public:
    FakeUserRepository() = default;
    ~FakeUserRepository() override = default;

    FakeUserRepository(const FakeUserRepository&) = delete;
    FakeUserRepository& operator=(const FakeUserRepository&) = delete;

    bool findByUsername(const std::string& username, std::string& outHash,
                        int& outRating, std::int64_t& outUserId) const override;
    std::int64_t insertUser(const std::string& username,
                            const std::string& passwordHash, int rating) override;
    int getRating(const std::string& username) const override;
    void setRating(const std::string& username, int rating) override;
};

#endif
