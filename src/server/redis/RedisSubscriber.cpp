#include "server/redis/RedisSubscriber.h"

#include "server/redis/RedisClient.h"

#include <hiredis.h>

#include <stdexcept>
#include <string>

namespace {

bool isTimeoutError(const redisContext* ctx) {
    if (ctx == nullptr) {
        return false;
    }
#ifdef REDIS_ERR_TIMEOUT
    if (ctx->err == REDIS_ERR_TIMEOUT) {
        return true;
    }
#endif
    if (ctx->errstr == nullptr) {
        return false;
    }
    const std::string msg = ctx->errstr;
    // Linux socket timeouts often surface as EAGAIN / EWOULDBLOCK, not
    // REDIS_ERR_TIMEOUT — treat those as soft poll timeouts so the loop continues.
    return msg.find("timeout") != std::string::npos ||
           msg.find("Timeout") != std::string::npos ||
           msg.find("Resource temporarily unavailable") != std::string::npos ||
           msg.find("Would block") != std::string::npos;
}

}  // namespace

RedisSubscriber::RedisSubscriber(const std::string& url) {
    const RedisEndpoint ep = parseRedisEndpoint(url);
    redisContext* raw = redisConnect(ep.host.c_str(), ep.port);
    ctx_ = raw;
    if (raw == nullptr || raw->err != 0) {
        const std::string msg =
            raw != nullptr ? raw->errstr : "redisConnect returned null";
        if (raw != nullptr) {
            redisFree(raw);
        }
        ctx_ = nullptr;
        throw std::runtime_error("redis subscribe connect failed: " + msg);
    }
    applySocketTimeoutMs(200);
}

RedisSubscriber::~RedisSubscriber() {
    requestStop();
    if (ctx_ != nullptr) {
        redisFree(static_cast<redisContext*>(ctx_));
        ctx_ = nullptr;
    }
}

void RedisSubscriber::applySocketTimeoutMs(int timeoutMs) {
    auto* ctx = static_cast<redisContext*>(ctx_);
    if (ctx == nullptr || timeoutMs <= 0) {
        return;
    }
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = static_cast<long>((timeoutMs % 1000) * 1000);
    if (redisSetTimeout(ctx, tv) != REDIS_OK) {
        throw std::runtime_error(std::string("redisSetTimeout failed: ") +
                                 ctx->errstr);
    }
}

void RedisSubscriber::throwIfBad(void* reply, const char* what) const {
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

void RedisSubscriber::subscribe(const std::string& channel) {
    if (channel.empty()) {
        throw std::invalid_argument("SUBSCRIBE requires non-empty channel");
    }
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(
        redisCommand(ctx, "SUBSCRIBE %s", channel.c_str()));
    throwIfBad(reply, "SUBSCRIBE");
    freeReplyObject(reply);
    stop_.store(false);
}

void RedisSubscriber::unsubscribe(const std::string& channel) {
    if (channel.empty()) {
        throw std::invalid_argument("UNSUBSCRIBE requires non-empty channel");
    }
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(
        redisCommand(ctx, "UNSUBSCRIBE %s", channel.c_str()));
    throwIfBad(reply, "UNSUBSCRIBE");
    freeReplyObject(reply);
}

void RedisSubscriber::psubscribe(const std::string& pattern) {
    if (pattern.empty()) {
        throw std::invalid_argument("PSUBSCRIBE requires non-empty pattern");
    }
    auto* ctx = static_cast<redisContext*>(ctx_);
    redisReply* reply = static_cast<redisReply*>(
        redisCommand(ctx, "PSUBSCRIBE %s", pattern.c_str()));
    throwIfBad(reply, "PSUBSCRIBE");
    freeReplyObject(reply);
    stop_.store(false);
}

void RedisSubscriber::requestStop() {
    stop_.store(true);
}

void RedisSubscriber::run(MessageHandler handler) {
    if (!handler) {
        throw std::invalid_argument("RedisSubscriber::run requires a handler");
    }
    auto* ctx = static_cast<redisContext*>(ctx_);
    while (!stop_.load()) {
        void* rawReply = nullptr;
        const int status = redisGetReply(ctx, &rawReply);
        if (status != REDIS_OK) {
            if (isTimeoutError(ctx)) {
                // Clear sticky timeout error so the next poll can proceed.
                ctx->err = 0;
                if (ctx->errstr != nullptr) {
                    ctx->errstr[0] = '\0';
                }
                continue;
            }
            throw std::runtime_error(std::string("redisGetReply: ") +
                                     (ctx->errstr != nullptr ? ctx->errstr
                                                             : "failed"));
        }
        redisReply* reply = static_cast<redisReply*>(rawReply);
        if (reply == nullptr) {
            continue;
        }
        if (reply->type == REDIS_REPLY_ARRAY && reply->elements >= 3 &&
            reply->element[0] != nullptr &&
            reply->element[0]->type == REDIS_REPLY_STRING &&
            reply->element[0]->str != nullptr) {
            const std::string kind(reply->element[0]->str,
                                   static_cast<std::size_t>(reply->element[0]->len));
            // SUBSCRIBE: ["message", channel, payload]
            if (kind == "message" && reply->elements >= 3 &&
                reply->element[1] != nullptr && reply->element[2] != nullptr &&
                reply->element[1]->type == REDIS_REPLY_STRING &&
                reply->element[2]->type == REDIS_REPLY_STRING &&
                reply->element[1]->str != nullptr &&
                reply->element[2]->str != nullptr) {
                const std::string channel(
                    reply->element[1]->str,
                    static_cast<std::size_t>(reply->element[1]->len));
                const std::string payload(
                    reply->element[2]->str,
                    static_cast<std::size_t>(reply->element[2]->len));
                freeReplyObject(reply);
                handler(channel, payload);
                continue;
            }
            // PSUBSCRIBE: ["pmessage", pattern, channel, payload]
            if (kind == "pmessage" && reply->elements >= 4 &&
                reply->element[2] != nullptr && reply->element[3] != nullptr &&
                reply->element[2]->type == REDIS_REPLY_STRING &&
                reply->element[3]->type == REDIS_REPLY_STRING &&
                reply->element[2]->str != nullptr &&
                reply->element[3]->str != nullptr) {
                const std::string channel(
                    reply->element[2]->str,
                    static_cast<std::size_t>(reply->element[2]->len));
                const std::string payload(
                    reply->element[3]->str,
                    static_cast<std::size_t>(reply->element[3]->len));
                freeReplyObject(reply);
                handler(channel, payload);
                continue;
            }
        }
        freeReplyObject(reply);
    }
}
