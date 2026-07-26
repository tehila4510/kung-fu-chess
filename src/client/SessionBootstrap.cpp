#include "client/SessionBootstrap.h"

#include "protocol/StateDeserializer.h"
#include "util/Env.h"
#include "util/Logger.h"

#include <sstream>
#include <string>

namespace client {
namespace {

bool startsWith(const std::string& line, const char* prefix) {
    const std::size_t n = std::char_traits<char>::length(prefix);
    return line.size() >= n && line.compare(0, n, prefix) == 0;
}

}  // namespace

int SessionBootstrap::authTimeoutMs() {
    return envOrInt("AUTH_TIMEOUT_MS", kDefaultAuthTimeoutMs);
}

BootstrapResult SessionBootstrap::run(WebSocketClient& client,
                                      const std::string& host,
                                      std::uint16_t port, std::istream& in,
                                      std::ostream& out, Logger* logger) {
    BootstrapResult result;

    try {
        std::ostringstream oss;
        oss << "Connecting to ws://" << host << ":" << port << "...";
        const std::string msg = oss.str();
        if (logger != nullptr) {
            logger->log(LogLevel::Info, "Auth", msg, out);
        } else {
            out << msg << '\n';
        }
        client.connect(host, port);
    } catch (const std::exception& ex) {
        result.error = ex.what();
        return result;
    }

    // Wait for auth_required (ignore unrelated frames).
    bool sawAuthRequired = false;
    const auto deadlineWait = [&](int timeoutMs) -> protocol::RemoteMessage {
        const auto raw = client.inboundQueue().waitForMessage(timeoutMs);
        if (!raw) {
            return protocol::RemoteMessage{};
        }
        return protocol::deserializeRemoteMessage(*raw);
    };

    {
        const int stepMs = 5000;
        int waited = 0;
        const int authTimeoutMs = SessionBootstrap::authTimeoutMs();
        while (waited < authTimeoutMs) {
            const protocol::RemoteMessage msg = deadlineWait(stepMs);
            waited += stepMs;
            if (msg.kind == protocol::RemoteMessageKind::AuthRequired) {
                sawAuthRequired = true;
                break;
            }
            if (msg.kind == protocol::RemoteMessageKind::Disconnected) {
                result.error = "Disconnected before AUTH: " + msg.reason;
                return result;
            }
            if (msg.kind == protocol::RemoteMessageKind::Unknown &&
                !client.isConnected()) {
                result.error = "Connection lost before AUTH.";
                return result;
            }
        }
    }

    if (!sawAuthRequired) {
        result.error = "Timed out waiting for auth_required.";
        return result;
    }

    out << "Server requires AUTH. Enter: AUTH <username> <password>\n";

    while (true) {
        out << "> " << std::flush;
        std::string line;
        if (!std::getline(in, line)) {
            result.error = "STDIN closed before AUTH completed.";
            return result;
        }
        if (line.empty()) {
            continue;
        }
        if (!startsWith(line, "AUTH ")) {
            out << "Expected AUTH <username> <password>\n";
            continue;
        }

        client.send(line);

        bool done = false;
        const int stepMs = 5000;
        int waited = 0;
        const int authTimeoutMs = SessionBootstrap::authTimeoutMs();
        while (waited < authTimeoutMs && !done) {
            const protocol::RemoteMessage msg = deadlineWait(stepMs);
            waited += stepMs;

            if (msg.kind == protocol::RemoteMessageKind::AuthOk) {
                result.ok = true;
                result.username = msg.authOk.username;
                result.password = line.substr(5);  // after "AUTH "
                // Prefer server username; keep password token after first space.
                const std::size_t sp = result.password.find(' ');
                if (sp != std::string::npos) {
                    result.password = result.password.substr(sp + 1);
                }
                result.rating = msg.authOk.rating;
                result.role = msg.authOk.role;
                std::ostringstream oss;
                oss << "Authenticated as " << result.username << " (rating "
                    << result.rating << ", role " << result.role << ")";
                const std::string okMsg = oss.str();
                if (logger != nullptr) {
                    logger->log(LogLevel::Info, "Auth", okMsg, out);
                } else {
                    out << okMsg << '\n';
                }
                return result;
            }
            if (msg.kind == protocol::RemoteMessageKind::Error) {
                std::ostringstream oss;
                oss << "AUTH failed: " << msg.reason
                    << ". Try again (AUTH <user> <pass>).";
                const std::string failMsg = oss.str();
                if (logger != nullptr) {
                    logger->log(LogLevel::Warn, "Auth", failMsg, out);
                } else {
                    out << failMsg << '\n';
                }
                done = true;
                break;
            }
            if (msg.kind == protocol::RemoteMessageKind::Disconnected) {
                result.error = "Disconnected during AUTH: " + msg.reason;
                return result;
            }
        }
        if (!done) {
            result.error = "Timed out waiting for auth_ok.";
            return result;
        }
    }
}

}  // namespace client
