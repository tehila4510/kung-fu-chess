#include "client/ClientApplication.h"
#include "bus/EventBus.h"
#include "bus/GameEvent.h"
#include "client/IMatchmaker.h"
#include "client/RemoteBoardInput.h"
#include "client/RemoteStateSource.h"
#include "client/SessionBootstrap.h"
#include "client/WebSocketClient.h"
#include "graphics/AssetPaths.h"
#include "graphics/BoardLayoutLoader.h"
#include "graphics/IFrameSideEffects.h"
#include "util/Env.h"
#include "util/Logger.h"
#include "view/Img.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

struct CliOptions {
    std::string host;
    std::uint16_t port = 0;
};

CliOptions parseArgs(int argc, char** argv) {
    CliOptions opts;
    opts.host = envOr("WS_HOST", "127.0.0.1");
    opts.port = envOrUint16("WS_PORT", 9002);
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) {
            opts.host = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            opts.port = static_cast<std::uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: KungFuChessGraphics [--host H] [--port P]\n"
                      << "  Online client: ws://WS_HOST:WS_PORT from .env "
                         "(fallback 127.0.0.1:9002)\n"
                      << "  Local play: use KungFuChess.exe (console stdin mode)\n";
            std::exit(0);
        } else {
            std::cerr << "Unknown argument: " << arg << '\n'
                      << "Local offline play uses KungFuChess.exe, not this binary.\n";
            std::exit(1);
        }
    }
    return opts;
}

int runOnline(const graphics::BoardLayout& layout, view::Img background,
              const CliOptions& opts, Logger& logger) {
    client::WebSocketClient client;
    client.setLogger(&logger);
    const client::BootstrapResult auth =
        client::SessionBootstrap{}.run(client, opts.host, opts.port, std::cin,
                                       std::cout, &logger);
    if (!auth.ok) {
        logger.log(LogLevel::Error, "Auth", "AUTH failed: " + auth.error,
                   std::cerr);
        return 1;
    }

    client::RemoteStateSource frameSource(client.inboundQueue());
    frameSource.setIdentity(auth.username, auth.rating);
    frameSource.configureReconnect(client, opts.host, opts.port, auth.password);
    frameSource.setLogger(&logger);
    EventBus bus;
    frameSource.setEventBus(&bus);
    client::WsMatchmaker matchmaker(client, frameSource);
    client::RemoteBoardInput boardInput(client, frameSource, &logger);
    graphics::NoOpFrameSideEffects sideEffects;

    client::ClientApplication app(layout, std::move(background), frameSource,
                                  matchmaker, boardInput, sideEffects, &bus,
                                  &logger);
    return app.run();
}

}  // namespace

int main(int argc, char** argv) {
    try {
        loadDotEnv();
        Logger logger(envOr("CLIENT_LOG_PATH", "logs/client.log"));
        const CliOptions opts = parseArgs(argc, argv);

        const graphics::BoardLayout layout =
            graphics::BoardLayoutLoader{}.load(graphics::AssetPaths::boardCsv());

        view::Img background;
        background.read(graphics::AssetPaths::boardImage());

        return runOnline(layout, std::move(background), opts, logger);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        view::Img::destroyWindows();
        return 1;
    }
}
