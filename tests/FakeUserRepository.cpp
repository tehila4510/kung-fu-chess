#include "FakeUserRepository.h"

#include <stdexcept>

bool FakeUserRepository::findByUsername(const std::string& username,
                                        std::string& outHash, int& outRating,
                                        std::int64_t& outUserId) const {
    const auto it = users_.find(username);
    if (it == users_.end()) {
        return false;
    }
    outHash = it->second.passwordHash;
    outRating = it->second.rating;
    outUserId = it->second.userId;
    return true;
}

std::int64_t FakeUserRepository::insertUser(const std::string& username,
                                            const std::string& passwordHash,
                                            int rating) {
    if (users_.count(username) != 0) {
        throw std::invalid_argument("user already exists: " + username);
    }
    const std::int64_t userId = nextUserId_++;
    users_[username] = Row{passwordHash, rating, userId};
    return userId;
}

int FakeUserRepository::getRating(const std::string& username) const {
    const auto it = users_.find(username);
    if (it == users_.end()) {
        throw std::invalid_argument("unknown user: " + username);
    }
    return it->second.rating;
}

void FakeUserRepository::setRating(const std::string& username, int rating) {
    const auto it = users_.find(username);
    if (it == users_.end()) {
        throw std::invalid_argument("unknown user: " + username);
    }
    it->second.rating = rating;
}
