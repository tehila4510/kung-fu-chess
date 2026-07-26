#include "auth/PasswordHasher.h"

#include "util/Env.h"

#include <bcrypt/bcrypt.h>

#include <stdexcept>

namespace {

constexpr int kDefaultBcryptWorkFactor = 10;

}  // namespace

std::string PasswordHasher::hash(const std::string& password) {
    char salt[BCRYPT_HASHSIZE];
    char out[BCRYPT_HASHSIZE];
    const int workFactor =
        envOrInt("BCRYPT_WORK_FACTOR", kDefaultBcryptWorkFactor);
    if (bcrypt_gensalt(workFactor, salt) != 0) {
        throw std::runtime_error("bcrypt_gensalt failed");
    }
    if (bcrypt_hashpw(password.c_str(), salt, out) != 0) {
        throw std::runtime_error("bcrypt_hashpw failed");
    }
    return std::string(out);
}

bool PasswordHasher::verify(const std::string& password, const std::string& storedHash) {
    return bcrypt_checkpw(password.c_str(), storedHash.c_str()) == 0;
}
