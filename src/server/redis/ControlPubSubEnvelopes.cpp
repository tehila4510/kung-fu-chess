#include "server/redis/ControlPubSubEnvelopes.h"

#include <nlohmann/json.hpp>

namespace {

const std::vector<std::string> kAuthTypes = {
    "play",       "create_room", "join_room", "leave_room",
    "disconnect", "rebind",      "resign",
};

bool isKnownAuthType(const std::string& type) {
    for (const std::string& known : kAuthTypes) {
        if (known == type) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::string serializeAuthInboxEnvelope(const AuthInboxEnvelope& envelope) {
    const nlohmann::json root = {
        {"type", envelope.type},
        {"userId", envelope.userId},
        {"edgeId", envelope.edgeId},
        {"username", envelope.username},
        {"rating", envelope.rating},
        {"roomId", envelope.roomId},
        {"code", envelope.code},
    };
    return root.dump();
}

std::optional<AuthInboxEnvelope> parseAuthInboxEnvelope(
    const std::string& jsonText) {
    try {
        const nlohmann::json root = nlohmann::json::parse(jsonText);
        if (!root.is_object()) {
            return std::nullopt;
        }
        AuthInboxEnvelope out;
        out.type = root.value("type", "");
        if (!isKnownAuthType(out.type)) {
            return std::nullopt;
        }
        out.userId = root.value("userId", static_cast<std::int64_t>(0));
        out.edgeId = root.value("edgeId", "");
        out.username = root.value("username", "");
        out.rating = root.value("rating", 0);
        out.roomId = root.value("roomId", "");
        out.code = root.value("code", "");
        if (out.userId <= 0) {
            return std::nullopt;
        }
        return out;
    } catch (...) {
        return std::nullopt;
    }
}

std::string serializeEdgeInboxEnvelope(const EdgeInboxEnvelope& envelope) {
    nlohmann::json directives = nlohmann::json::array();
    for (const EdgeClientDirective& d : envelope.directives) {
        nlohmann::json messages = nlohmann::json::array();
        for (const std::string& body : d.messages) {
            messages.push_back(body);
        }
        nlohmann::json item = {
            {"userId", d.userId},
            {"setState", d.setState},
            {"matchId", d.matchId},
            {"color", std::string(1, d.color)},
            {"roomCode", d.roomCode},
            {"setRoomBound", d.setRoomBound},
            {"roomBound", d.roomBound},
            {"boundRoomId", d.boundRoomId},
            {"messages", messages},
        };
        directives.push_back(std::move(item));
    }
    const nlohmann::json root = {
        {"type", envelope.type.empty() ? "edge_deliver" : envelope.type},
        {"directives", directives},
    };
    return root.dump();
}

std::optional<EdgeInboxEnvelope> parseEdgeInboxEnvelope(
    const std::string& jsonText) {
    try {
        const nlohmann::json root = nlohmann::json::parse(jsonText);
        if (!root.is_object()) {
            return std::nullopt;
        }
        EdgeInboxEnvelope out;
        out.type = root.value("type", "edge_deliver");
        if (out.type != "edge_deliver") {
            return std::nullopt;
        }
        if (!root.contains("directives") || !root["directives"].is_array()) {
            return std::nullopt;
        }
        for (const nlohmann::json& item : root["directives"]) {
            if (!item.is_object()) {
                continue;
            }
            EdgeClientDirective d;
            d.userId = item.value("userId", static_cast<std::int64_t>(0));
            d.setState = item.value("setState", "");
            d.matchId = item.value("matchId", -1);
            const std::string color = item.value("color", "?");
            d.color = color.empty() ? '?' : color[0];
            d.roomCode = item.value("roomCode", "");
            d.setRoomBound = item.value("setRoomBound", false);
            d.roomBound = item.value("roomBound", false);
            d.boundRoomId = item.value("boundRoomId", "");
            if (item.contains("messages") && item["messages"].is_array()) {
                for (const nlohmann::json& body : item["messages"]) {
                    if (body.is_string()) {
                        d.messages.push_back(body.get<std::string>());
                    }
                }
            }
            if (d.userId > 0) {
                out.directives.push_back(std::move(d));
            }
        }
        return out;
    } catch (...) {
        return std::nullopt;
    }
}
