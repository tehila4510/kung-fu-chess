#include "server/redis/RoomPubSubChannels.h"

#include <cstddef>

std::string roomCommandChannel(const std::string& roomId) {
    return "room:" + roomId;
}

std::string roomUpdatesChannel(const std::string& roomId) {
    return "room:" + roomId + ":updates";
}

std::string authInboxChannel(const std::string& authContainerId) {
    return "auth:" + authContainerId + ":inbox";
}

std::string edgeInboxChannel(const std::string& edgeContainerId) {
    return "edge:" + edgeContainerId + ":inbox";
}

const char* roomCommandSubscribePattern() {
    return "room:*";
}

const char* roomUpdatesSubscribePattern() {
    return "room:*:updates";
}

bool isRoomUpdatesChannel(const std::string& channel) {
    static constexpr const char kSuffix[] = ":updates";
    constexpr std::size_t kSuffixLen = sizeof(kSuffix) - 1;
    return channel.size() > kSuffixLen &&
           channel.compare(channel.size() - kSuffixLen, kSuffixLen, kSuffix) == 0;
}

std::optional<std::string> parseRoomIdFromCommandChannel(const std::string& channel) {
    static constexpr const char kPrefix[] = "room:";
    constexpr std::size_t kPrefixLen = sizeof(kPrefix) - 1;
    if (channel.rfind(kPrefix, 0) != 0 || isRoomUpdatesChannel(channel)) {
        return std::nullopt;
    }
    const std::string roomId = channel.substr(kPrefixLen);
    if (roomId.empty() || roomId.find(':') != std::string::npos) {
        return std::nullopt;
    }
    return roomId;
}

std::optional<std::string> parseRoomIdFromUpdatesChannel(const std::string& channel) {
    static constexpr const char kPrefix[] = "room:";
    static constexpr const char kSuffix[] = ":updates";
    constexpr std::size_t kPrefixLen = sizeof(kPrefix) - 1;
    constexpr std::size_t kSuffixLen = sizeof(kSuffix) - 1;
    if (channel.rfind(kPrefix, 0) != 0 || !isRoomUpdatesChannel(channel)) {
        return std::nullopt;
    }
    const std::size_t idLen = channel.size() - kPrefixLen - kSuffixLen;
    if (idLen == 0) {
        return std::nullopt;
    }
    return channel.substr(kPrefixLen, idLen);
}
