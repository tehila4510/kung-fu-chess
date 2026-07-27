#ifndef GAME_SNAPSHOT_H
#define GAME_SNAPSHOT_H

#include <string>
#include <vector>

struct GameSnapshot {
    std::vector<std::vector<std::string>> cells;
    bool gameOver = false;
};

#endif
