#ifndef SESSION_BOOTSTRAP_H
#define SESSION_BOOTSTRAP_H

#include "client/WebSocketClient.h"

#include <cstdint>
#include <iostream>
#include <string>

class Logger;

namespace client {

struct BootstrapResult {
    bool ok = false;
    std::string username;
    std::string password;  // retained in memory for lightweight seat-resume re-AUTH
    int rating = 0;
    std::string role;
    std::string error;
};

// Blocking shell AUTH before any OpenCV window. Uses AUTH <user> <pass> lines.
class SessionBootstrap {
public:
    // Fallback when AUTH_TIMEOUT_MS unset.
    static constexpr int kDefaultAuthTimeoutMs = 60000;

    static int authTimeoutMs();

    BootstrapResult run(WebSocketClient& client, const std::string& host,
                        std::uint16_t port, std::istream& in, std::ostream& out,
                        Logger* logger = nullptr);
};

}  // namespace client

#endif
