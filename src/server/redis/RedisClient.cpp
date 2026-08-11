#include "server/redis/RedisClient.h"

#include <hiredis.h>

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

RedisEndpoint parseRedisEndpoint(const std::string& url) {
    RedisEndpoint out;
    std::string rest = url;
    if (rest.rfind("redis://", 0) == 0) {
        rest = rest.substr(8);
    } else if (rest.rfind("rediss://", 0) == 0) {
        throw std::invalid_argument("TLS Redis URLs (rediss://) are not supported yet");
    }

    // Strip path /db
    const auto slash = rest.find('/');
    if (slash != std::string::npos) {
        rest = rest.substr(0, slash);
    }

    const auto colon = rest.rfind(':');
    if (colon == std::string::npos) {
        if (!rest.empty()) {
            out.host = rest;
        }
        return out;
    }

    out.host = rest.substr(0, colon);
    if (out.host.empty()) {
        out.host = "127.0.0.1";
    }
    const std::string portText = rest.substr(colon + 1);
    if (!portText.empty()) {
        out.port = std::atoi(portText.c_str());
    }
    if (out.port <= 0 || out.port > 65535) {
        throw std::invalid_argument("invalid Redis port in REDIS_URL");
    }
    return out;
}

RedisClient::RedisClient(const std::string& url) {
    const RedisEndpoint parsed = parseRedisEndpoint(url);
    redisContext* raw = redisConnect(parsed.host.c_str(), parsed.port);
    ctx_ = raw;
    if (raw == nullptr || raw->err != 0) {
        const std::string msg =
            raw != nullptr ? raw->errstr : "redisConnect returned null";
        if (raw != nullptr) {
            redisFree(raw);
        }
        ctx_ = nullptr;
        throw std::runtime_error("redis connect failed: " + msg);
    }
    ping();
}

RedisClient::~RedisClient() {
    if (ctx_ != nullptr) {
        redisFree(static_cast<redisContext*>(ctx_));
        ctx_ = nullptr;
    }
}

void RedisClient::throwIfBad(void* reply, const char* what) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    if (reply == nullptr) {
        const char* msg = ctx != nullptr ? ctx->errstr : "null reply";
        throw std::runtime_error(std::string(what) + ": " + msg);
    }
    auto* r = static_cast<redisReply*>(reply);
    if (r->type == REDIS_REPLY_ERROR) {
        const std::string msg = r->str != nullptr ? r->str : "REDIS_REPLY_ERROR";
        freeReplyObject(r);
        throw std::runtime_error(std::string(what) + ": " + msg);
    }
}

void* RedisClient::command(const char* format, ...) {
    auto* ctx = static_cast<redisContext*>(ctx_);
    va_list ap;
    va_start(ap, format);
    void* reply = redisvCommand(ctx, format, ap);
    va_end(ap);
    return reply;
}

void RedisClient::ping() const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(redisCommand(ctx, "PING"));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("PING: ") +
                                 (ctx != nullptr ? ctx->errstr : "null"));
    }
    const bool ok =
        reply->type == REDIS_REPLY_STATUS && reply->str != nullptr &&
        std::string(reply->str) == "PONG";
    freeReplyObject(reply);
    if (!ok) {
        throw std::runtime_error("PING: unexpected reply");
    }
}

void RedisClient::set(const std::string& key, const std::string& value) {
    redisReply* reply = static_cast<redisReply*>(
        command("SET %s %s", key.c_str(), value.c_str()));
    throwIfBad(reply, "SET");
    freeReplyObject(reply);
}

bool RedisClient::setNxEx(const std::string& key, const std::string& value,
                          int ttlSeconds) {
    if (ttlSeconds <= 0) {
        return false;
    }
    redisReply* reply = static_cast<redisReply*>(command(
        "SET %s %s NX EX %d", key.c_str(), value.c_str(), ttlSeconds));
    if (reply == nullptr) {
        auto* ctx = static_cast<redisContext*>(ctx_);
        throw std::runtime_error(std::string("SET NX EX: ") +
                                 (ctx != nullptr ? ctx->errstr : "null"));
    }
    if (reply->type == REDIS_REPLY_NIL) {
        freeReplyObject(reply);
        return false;
    }
    throwIfBad(reply, "SET NX EX");
    freeReplyObject(reply);
    return true;
}

std::optional<std::string> RedisClient::get(const std::string& key) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply =
        static_cast<redisReply*>(redisCommand(ctx, "GET %s", key.c_str()));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("GET: ") + ctx->errstr);
    }
    if (reply->type == REDIS_REPLY_NIL) {
        freeReplyObject(reply);
        return std::nullopt;
    }
    if (reply->type != REDIS_REPLY_STRING || reply->str == nullptr) {
        freeReplyObject(reply);
        throw std::runtime_error("GET: unexpected reply type");
    }
    std::string value(reply->str, static_cast<std::size_t>(reply->len));
    freeReplyObject(reply);
    return value;
}

void RedisClient::del(const std::string& key) {
    redisReply* reply =
        static_cast<redisReply*>(command("DEL %s", key.c_str()));
    throwIfBad(reply, "DEL");
    freeReplyObject(reply);
}

void RedisClient::sadd(const std::string& key, const std::string& member) {
    redisReply* reply = static_cast<redisReply*>(
        command("SADD %s %s", key.c_str(), member.c_str()));
    throwIfBad(reply, "SADD");
    freeReplyObject(reply);
}

void RedisClient::srem(const std::string& key, const std::string& member) {
    redisReply* reply = static_cast<redisReply*>(
        command("SREM %s %s", key.c_str(), member.c_str()));
    throwIfBad(reply, "SREM");
    freeReplyObject(reply);
}

std::vector<std::string> RedisClient::smembers(const std::string& key) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply =
        static_cast<redisReply*>(redisCommand(ctx, "SMEMBERS %s", key.c_str()));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("SMEMBERS: ") + ctx->errstr);
    }
    if (reply->type != REDIS_REPLY_ARRAY) {
        freeReplyObject(reply);
        throw std::runtime_error("SMEMBERS: unexpected reply type");
    }
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(reply->elements));
    for (std::size_t i = 0; i < reply->elements; ++i) {
        const redisReply* el = reply->element[i];
        if (el != nullptr && el->type == REDIS_REPLY_STRING && el->str != nullptr) {
            out.emplace_back(el->str, static_cast<std::size_t>(el->len));
        }
    }
    freeReplyObject(reply);
    return out;
}

void RedisClient::zadd(const std::string& key, double score,
                       const std::string& member) {
    redisReply* reply = static_cast<redisReply*>(command(
        "ZADD %s %f %s", key.c_str(), score, member.c_str()));
    throwIfBad(reply, "ZADD");
    freeReplyObject(reply);
}

void RedisClient::zrem(const std::string& key, const std::string& member) {
    redisReply* reply = static_cast<redisReply*>(
        command("ZREM %s %s", key.c_str(), member.c_str()));
    throwIfBad(reply, "ZREM");
    freeReplyObject(reply);
}

std::vector<std::string> RedisClient::zrangeByScore(const std::string& key,
                                                    double min,
                                                    double max) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(redisCommand(
        ctx, "ZRANGEBYSCORE %s %f %f", key.c_str(), min, max));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("ZRANGEBYSCORE: ") + ctx->errstr);
    }
    if (reply->type != REDIS_REPLY_ARRAY) {
        freeReplyObject(reply);
        throw std::runtime_error("ZRANGEBYSCORE: unexpected reply type");
    }
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(reply->elements));
    for (std::size_t i = 0; i < reply->elements; ++i) {
        const redisReply* el = reply->element[i];
        if (el != nullptr && el->type == REDIS_REPLY_STRING && el->str != nullptr) {
            out.emplace_back(el->str, static_cast<std::size_t>(el->len));
        }
    }
    freeReplyObject(reply);
    return out;
}

std::vector<std::string> RedisClient::zrangeAll(const std::string& key) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply =
        static_cast<redisReply*>(redisCommand(ctx, "ZRANGE %s 0 -1", key.c_str()));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("ZRANGE: ") + ctx->errstr);
    }
    if (reply->type != REDIS_REPLY_ARRAY) {
        freeReplyObject(reply);
        throw std::runtime_error("ZRANGE: unexpected reply type");
    }
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(reply->elements));
    for (std::size_t i = 0; i < reply->elements; ++i) {
        const redisReply* el = reply->element[i];
        if (el != nullptr && el->type == REDIS_REPLY_STRING && el->str != nullptr) {
            out.emplace_back(el->str, static_cast<std::size_t>(el->len));
        }
    }
    freeReplyObject(reply);
    return out;
}

std::optional<double> RedisClient::zscore(const std::string& key,
                                          const std::string& member) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(
        redisCommand(ctx, "ZSCORE %s %s", key.c_str(), member.c_str()));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("ZSCORE: ") + ctx->errstr);
    }
    if (reply->type == REDIS_REPLY_NIL) {
        freeReplyObject(reply);
        return std::nullopt;
    }
    if (reply->type != REDIS_REPLY_STRING || reply->str == nullptr) {
        freeReplyObject(reply);
        throw std::runtime_error("ZSCORE: unexpected reply type");
    }
    const double score = std::atof(reply->str);
    freeReplyObject(reply);
    return score;
}

std::size_t RedisClient::zcard(const std::string& key) const {
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply =
        static_cast<redisReply*>(redisCommand(ctx, "ZCARD %s", key.c_str()));
    if (reply == nullptr) {
        throw std::runtime_error(std::string("ZCARD: ") + ctx->errstr);
    }
    if (reply->type != REDIS_REPLY_INTEGER) {
        freeReplyObject(reply);
        throw std::runtime_error("ZCARD: unexpected reply type");
    }
    const std::size_t n = static_cast<std::size_t>(reply->integer);
    freeReplyObject(reply);
    return n;
}

std::int64_t RedisClient::publish(const std::string& channel,
                                  const std::string& message) {
    if (channel.empty()) {
        throw std::invalid_argument("PUBLISH requires non-empty channel");
    }
    redisReply* reply = static_cast<redisReply*>(command(
        "PUBLISH %s %s", channel.c_str(), message.c_str()));
    throwIfBad(reply, "PUBLISH");
    if (reply->type != REDIS_REPLY_INTEGER) {
        freeReplyObject(reply);
        throw std::runtime_error("PUBLISH: unexpected reply type");
    }
    const std::int64_t receivers = static_cast<std::int64_t>(reply->integer);
    freeReplyObject(reply);
    return receivers;
}
