#include "server/redis/RoomPubSubEnvelopes.h"

#include <nlohmann/json.hpp>

std::string serializeSeatCommandEnvelope(const SeatCommandEnvelope& envelope) {
    const nlohmann::json root = {
        {"type", "seat_command"},
        {"roomId", envelope.roomId},
        {"userId", envelope.userId},
        {"edgeId", envelope.edgeId},
        {"wire", envelope.wire},
    };
    return root.dump();
}

std::optional<SeatCommandEnvelope> parseSeatCommandEnvelope(
    const std::string& jsonText) {
    try {
        const nlohmann::json root = nlohmann::json::parse(jsonText);
        if (!root.is_object()) {
            return std::nullopt;
        }
        if (root.value("type", "") != "seat_command") {
            return std::nullopt;
        }
        SeatCommandEnvelope out;
        out.roomId = root.value("roomId", "");
        out.userId = root.value("userId", static_cast<std::int64_t>(0));
        out.edgeId = root.value("edgeId", "");
        out.wire = root.value("wire", "");
        if (out.roomId.empty() || out.userId <= 0 || out.wire.empty()) {
            return std::nullopt;
        }
        return out;
    } catch (...) {
        return std::nullopt;
    }
}

std::string serializeRoomUpdatesEnvelope(const RoomUpdatesEnvelope& envelope) {
    nlohmann::json payloads = nlohmann::json::array();
    for (const OutboundMessage& msg : envelope.payloads) {
        payloads.push_back({
            {"userId", msg.userId},
            {"body", msg.payload},
        });
    }
    const nlohmann::json root = {
        {"roomId", envelope.roomId},
        {"payloads", payloads},
    };
    return root.dump();
}

std::optional<RoomUpdatesEnvelope> parseRoomUpdatesEnvelope(
    const std::string& jsonText) {
    try {
        const nlohmann::json root = nlohmann::json::parse(jsonText);
        if (!root.is_object()) {
            return std::nullopt;
        }
        RoomUpdatesEnvelope out;
        out.roomId = root.value("roomId", "");
        if (out.roomId.empty() || !root.contains("payloads") ||
            !root["payloads"].is_array()) {
            return std::nullopt;
        }
        for (const nlohmann::json& item : root["payloads"]) {
            if (!item.is_object()) {
                continue;
            }
            OutboundMessage msg;
            msg.userId = item.value("userId", static_cast<std::int64_t>(0));
            msg.payload = item.value("body", "");
            if (msg.userId <= 0 || msg.payload.empty()) {
                continue;
            }
            out.payloads.push_back(std::move(msg));
        }
        return out;
    } catch (...) {
        return std::nullopt;
    }
}
