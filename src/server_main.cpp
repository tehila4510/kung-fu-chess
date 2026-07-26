#include "server/WebSocketServer.h"
#include "util/Env.h"

#include <iostream>

int main() {
    try {
        loadDotEnv();
        WebSocketServer server;
        return server.run();
    } catch (const std::exception& ex) {
        // Logger may not exist yet (e.g. DB/log open failure in ctor).
        std::cerr << "Fatal: " << ex.what() << '\n';
        return 1;
    }
}
