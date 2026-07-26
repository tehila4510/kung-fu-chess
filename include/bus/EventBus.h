#ifndef EVENT_BUS_H
#define EVENT_BUS_H

#include "bus/IGameEventListener.h"

#include <vector>

// Observer publish/subscribe bus. Publishers never know concrete subscribers.
// Wire fan-out to seated players and MatchRoom spectators is RoomManager::appendBroadcast,
// not an EventBus listener.
class EventBus {
    std::vector<IGameEventListener*> listeners_;
public:
    void subscribe(IGameEventListener* listener);
    void unsubscribe(IGameEventListener* listener);
    void publish(const GameEvent& event) const;
};

#endif
