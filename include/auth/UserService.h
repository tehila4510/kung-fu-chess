#ifndef USER_SERVICE_H
#define USER_SERVICE_H

#include "auth/AuthResult.h"
#include "auth/IUserRepository.h"

#include <string>

class Logger;

// Business rules for users: auth and ELO updates. No SQL, no wire parsing.
class UserService {
    IUserRepository& repo_;
    Logger* logger_ = nullptr;

public:
    explicit UserService(IUserRepository& repo, Logger* logger = nullptr);

    // Unknown username -> create with rating 1200. Known -> verify password.
    AuthResult loginOrRegister(const std::string& username, const std::string& password);

    void applyGameResult(const std::string& whiteUser, const std::string& blackUser,
                         char winnerColor);
    int getRating(const std::string& username) const;
};

#endif
