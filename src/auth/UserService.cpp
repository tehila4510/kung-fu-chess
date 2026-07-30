#include "auth/UserService.h"

#include "auth/Elo.h"
#include "auth/PasswordHasher.h"
#include "util/Logger.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

UserService::UserService(IUserRepository& repo, Logger* logger)
    : repo_(repo), logger_(logger) {}

AuthResult UserService::loginOrRegister(const std::string& username,
                                        const std::string& password) {
    AuthResult result;
    if (username.empty() || password.empty()) {
        result.reason = "invalid_auth";
        return result;
    }

    std::string storedHash;
    const int initialRating = elo::configuredInitialRating();
    int rating = initialRating;
    std::int64_t userId = 0;
    if (repo_.findByUsername(username, storedHash, rating, userId)) {
        if (!PasswordHasher::verify(password, storedHash)) {
            result.reason = "bad_password";
            return result;
        }
        result.ok = true;
        result.reason = "ok";
        result.rating = rating;
        result.userId = userId;
        return result;
    }

    const std::string hash = PasswordHasher::hash(password);
    userId = repo_.insertUser(username, hash, initialRating);

    result.ok = true;
    result.reason = "registered";
    result.rating = initialRating;
    result.userId = userId;
    return result;
}

void UserService::applyGameResult(const std::string& whiteUser,
                                  const std::string& blackUser, char winnerColor) {
    if (winnerColor != 'W' && winnerColor != 'B') {
        throw std::invalid_argument("winnerColor must be W or B");
    }

    const int ratingW = repo_.getRating(whiteUser);
    const int ratingB = repo_.getRating(blackUser);
    const double scoreW = (winnerColor == 'W') ? 1.0 : 0.0;
    const double scoreB = 1.0 - scoreW;

    const int newW = elo::updateRating(ratingW, ratingB, scoreW);
    const int newB = elo::updateRating(ratingB, ratingW, scoreB);
    repo_.setRating(whiteUser, newW);
    repo_.setRating(blackUser, newB);

    std::ostringstream oss;
    oss << "ELO update: " << whiteUser << " " << ratingW << "->" << newW
        << " | " << blackUser << " " << ratingB << "->" << newB
        << " (winner " << winnerColor << ")";
    if (logger_ != nullptr) {
        logger_->log(LogLevel::Info, "ELO", oss.str());
    } else {
        std::cout << oss.str() << '\n';
    }
}

int UserService::getRating(const std::string& username) const {
    return repo_.getRating(username);
}
