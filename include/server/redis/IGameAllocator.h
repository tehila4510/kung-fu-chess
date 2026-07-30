#ifndef I_GAME_ALLOCATOR_H
#define I_GAME_ALLOCATOR_H

#include <optional>
#include <string>

// Chooses which authoritative container hosts a new room.
// Separate from matchmaking (who plays whom).
class IGameAllocator {
public:
    virtual ~IGameAllocator() = default;

    // Round-robin over registered containers. Empty registry → nullopt.
    virtual std::optional<std::string> allocate() = 0;
};

#endif
