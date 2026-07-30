#ifndef SQLITE_USER_REPOSITORY_H
#define SQLITE_USER_REPOSITORY_H

#include "auth/IUserRepository.h"

#include <string>

// SQLite-backed IUserRepository. All SQL stays in the .cpp.
class SqliteUserRepository : public IUserRepository {
    void* db_ = nullptr;  // sqlite3*
    std::string path_;

    void ensureSchema();

public:
    explicit SqliteUserRepository(const std::string& dbPath);
    ~SqliteUserRepository() override;

    SqliteUserRepository(const SqliteUserRepository&) = delete;
    SqliteUserRepository& operator=(const SqliteUserRepository&) = delete;

    bool findByUsername(const std::string& username, std::string& outHash,
                        int& outRating) const override;
    void insertUser(const std::string& username, const std::string& passwordHash,
                    int rating) override;
    int getRating(const std::string& username) const override;
    void setRating(const std::string& username, int rating) override;
};

#endif
