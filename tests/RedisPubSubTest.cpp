#include "doctest.h"

#include "server/redis/RedisClient.h"
#include "server/redis/RedisSubscriber.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

namespace {

const char* redisTestUrl() {
    const char* url = std::getenv("KFC_REDIS_TEST_URL");
    if (url != nullptr && url[0] != '\0') {
        return url;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("Redis PUBLISH/SUBSCRIBE round-trip (gated)") {
    const char* url = redisTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_REDIS_TEST_URL to run Redis integration test");
        return;
    }

    RedisClient publisher(url);
    RedisSubscriber subscriber(url);

    const std::string channel =
        "kfc:test:pubsub:" +
        std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string payload = "hello-step3";

    std::mutex mu;
    std::condition_variable cv;
    bool got = false;
    std::string gotChannel;
    std::string gotPayload;

    subscriber.subscribe(channel);
    std::thread reader([&] {
        subscriber.run([&](const std::string& ch, const std::string& body) {
            {
                std::lock_guard<std::mutex> lock(mu);
                gotChannel = ch;
                gotPayload = body;
                got = true;
            }
            cv.notify_one();
            subscriber.requestStop();
        });
    });

    // Subscribe is already registered on the dedicated connection.
    const std::int64_t receivers = publisher.publish(channel, payload);
    CHECK(receivers >= 1);

    {
        std::unique_lock<std::mutex> lock(mu);
        REQUIRE(cv.wait_for(lock, std::chrono::seconds(2), [&] { return got; }));
    }
    CHECK(gotChannel == channel);
    CHECK(gotPayload == payload);

    subscriber.requestStop();
    reader.join();
}
