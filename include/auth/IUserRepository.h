#ifndef I_USER_REPOSITORY_H
#define I_USER_REPOSITORY_H

#include <cstdint>
#include <string>

// Persistence port for users/ratings. No SQL or bcrypt here.
class IUserRepository {
public:
    virtual ~IUserRepository() = default;

    virtual bool findByUsername(const std::string& username, std::string& outHash,
                                int& outRating, std::int64_t& outUserId) const = 0;
    // Returns the assigned Postgres/synthetic user_id.
    virtual std::int64_t insertUser(const std::string& username,
                                    const std::string& passwordHash,
                                    int rating) = 0;
    virtual int getRating(const std::string& username) const = 0;
    virtual void setRating(const std::string& username, int rating) = 0;
};

#endif
