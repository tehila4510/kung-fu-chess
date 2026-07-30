#include "server/redis/SessionTicketService.h"

#include "util/Env.h"
#include "util/HmacSha256.h"

#include <cstdlib>
#include <chrono>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace {

std::string makeNonce() {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    std::uniform_int_distribution<std::uint64_t> dist;
    std::ostringstream oss;
    oss << std::hex << dist(rng) << dist(rng);
    return oss.str();
}

std::string canonicalPayload(std::int64_t userId, const std::string& roomId,
                             std::int64_t expUnix, const std::string& nonce) {
    std::ostringstream oss;
    oss << userId << '|' << roomId << '|' << expUnix << '|' << nonce;
    return oss.str();
}

bool splitTicket(const std::string& ticket, std::string& userIdPart,
                 std::string& roomId, std::string& expPart, std::string& nonce,
                 std::string& hmacPart) {
    const auto p1 = ticket.find('.');
    if (p1 == std::string::npos) {
        return false;
    }
    const auto p2 = ticket.find('.', p1 + 1);
    if (p2 == std::string::npos) {
        return false;
    }
    const auto p3 = ticket.find('.', p2 + 1);
    if (p3 == std::string::npos) {
        return false;
    }
    const auto p4 = ticket.find('.', p3 + 1);
    if (p4 == std::string::npos) {
        return false;
    }
    if (ticket.find('.', p4 + 1) != std::string::npos) {
        return false;
    }
    userIdPart = ticket.substr(0, p1);
    roomId = ticket.substr(p1 + 1, p2 - p1 - 1);
    expPart = ticket.substr(p2 + 1, p3 - p2 - 1);
    nonce = ticket.substr(p3 + 1, p4 - p3 - 1);
    hmacPart = ticket.substr(p4 + 1);
    return !userIdPart.empty() && !roomId.empty() && !expPart.empty() &&
           !nonce.empty() && !hmacPart.empty();
}

}  // namespace

int SessionTicketService::ticketTtlSeconds() {
    return envOrInt("SESSION_TICKET_TTL_S", kDefaultTicketTtlSeconds);
}

int SessionTicketService::usedTtlSeconds() {
    return envOrInt("SESSION_TICKET_USED_TTL_S", kDefaultUsedTtlSeconds);
}

std::string SessionTicketService::requireSecretFromEnv() {
    const char* v = std::getenv("SESSION_TICKET_SECRET");
    if (v == nullptr || v[0] == '\0') {
        throw std::invalid_argument(
            "SESSION_TICKET_SECRET is required (set in .env or process env)");
    }
    return std::string(v);
}

SessionTicketService::SessionTicketService(std::string secret,
                                           ISessionTicketStore& store)
    : secret_(std::move(secret)), store_(store) {
    if (secret_.empty()) {
        throw std::invalid_argument("SessionTicketService secret must be non-empty");
    }
}

std::string SessionTicketService::issue(std::int64_t userId,
                                        const std::string& roomId) {
    if (userId <= 0 || roomId.empty()) {
        throw std::invalid_argument("issue requires userId > 0 and non-empty roomId");
    }
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto nowSec =
        std::chrono::duration_cast<std::chrono::seconds>(now).count();
    const std::int64_t expUnix = nowSec + ticketTtlSeconds();
    const std::string nonce = makeNonce();
    const std::string mac =
        hmac_sha256::hmacHex(secret_, canonicalPayload(userId, roomId, expUnix, nonce));
    std::ostringstream oss;
    oss << userId << '.' << roomId << '.' << expUnix << '.' << nonce << '.' << mac;
    return oss.str();
}

SessionTicketStatus SessionTicketService::validate(const std::string& ticket,
                                                   std::int64_t userId,
                                                   const std::string& roomId) {
    std::string userIdPart;
    std::string ticketRoom;
    std::string expPart;
    std::string nonce;
    std::string hmacPart;
    if (!splitTicket(ticket, userIdPart, ticketRoom, expPart, nonce, hmacPart)) {
        return SessionTicketStatus::Invalid;
    }

    char* end = nullptr;
    const std::int64_t ticketUser =
        std::strtoll(userIdPart.c_str(), &end, 10);
    if (end == userIdPart.c_str() || *end != '\0') {
        return SessionTicketStatus::Invalid;
    }
    end = nullptr;
    const std::int64_t expUnix = std::strtoll(expPart.c_str(), &end, 10);
    if (end == expPart.c_str() || *end != '\0') {
        return SessionTicketStatus::Invalid;
    }

    if (ticketUser != userId || ticketRoom != roomId) {
        return SessionTicketStatus::Mismatch;
    }

    const std::string expected = hmac_sha256::hmacHex(
        secret_, canonicalPayload(ticketUser, ticketRoom, expUnix, nonce));
    if (expected.size() != hmacPart.size()) {
        return SessionTicketStatus::Invalid;
    }
    // Constant-time-ish compare for equal lengths.
    unsigned diff = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        diff |= static_cast<unsigned>(expected[i]) ^
                static_cast<unsigned>(hmacPart[i]);
    }
    if (diff != 0) {
        return SessionTicketStatus::Invalid;
    }

    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto nowSec =
        std::chrono::duration_cast<std::chrono::seconds>(now).count();
    if (nowSec > expUnix) {
        return SessionTicketStatus::Expired;
    }

    if (!store_.tryMarkUsed(nonce, usedTtlSeconds())) {
        return SessionTicketStatus::Replay;
    }
    return SessionTicketStatus::Ok;
}

const char* toString(SessionTicketStatus status) {
    static const std::unordered_map<SessionTicketStatus, const char*> labels = {
        {SessionTicketStatus::Ok, "ok"},
        {SessionTicketStatus::Invalid, "invalid_ticket"},
        {SessionTicketStatus::Expired, "ticket_expired"},
        {SessionTicketStatus::Replay, "ticket_replay"},
        {SessionTicketStatus::Mismatch, "ticket_mismatch"},
    };
    const auto it = labels.find(status);
    return it != labels.end() ? it->second : "invalid_ticket";
}
