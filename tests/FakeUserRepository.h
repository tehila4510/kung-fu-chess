#ifndef FAKE_USER_REPOSITORY_H
#define FAKE_USER_REPOSITORY_H

#include "auth/IUserRepository.h"

#include <string>
#include <unordered_map>

// In-memory IUserRepository for unit tests (no SQLite / Postgres).
class FakeUserRepository : public IUserRepository {
    struct Row {
        std::string passwordHash;
        int rating = 0;
    };

    std::unordered_map<std::string, Row> users_;

public:
    FakeUserRepository() = default;
    ~FakeUserRepository() override = default;

    FakeUserRepository(const FakeUserRepository&) = delete;
    FakeUserRepository& operator=(const FakeUserRepository&) = delete;

    bool findByUsername(const std::string& username, std::string& outHash,
                        int& outRating) const override;
    void insertUser(const std::string& username, const std::string& passwordHash,
                    int rating) override;
    int getRating(const std::string& username) const override;
    void setRating(const std::string& username, int rating) override;
};

#endif
