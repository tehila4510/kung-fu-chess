#ifndef AUTH_RESULT_H
#define AUTH_RESULT_H

#include <cstdint>
#include <string>

struct AuthResult {
    bool ok = false;
    std::string reason;
    int rating = 0;
    std::int64_t userId = 0;
};

#endif
