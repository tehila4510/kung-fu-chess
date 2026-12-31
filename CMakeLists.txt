cmake_minimum_required(VERSION 3.10)
project(KungFuChess)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

set(KFC_INCLUDE "${PROJECT_SOURCE_DIR}/include")
set(JSON_DIR "${PROJECT_SOURCE_DIR}/third_party/json/single_include")

set(MODEL_CORE_SOURCES
    src/model/Cell.cpp
    src/model/Board.cpp
    src/model/Piece.cpp
    src/model/Position.cpp
)
set(GAMESTATE_SOURCES src/model/GameState.cpp)
set(RULES_SOURCES
    src/rules/PieceRules.cpp
    src/rules/RuleEngine.cpp
)
set(REALTIME_SOURCES src/realtime/RealTimeArbiter.cpp)
set(ENGINE_CORE_SOURCES src/engine/GameEngine.cpp)
set(PROTOCOL_COMMON_SOURCES
    src/protocol/Algebraic.cpp
    src/protocol/CommandParser.cpp
)
set(PROTOCOL_SERVER_SOURCES
    src/protocol/StateSerializer.cpp
    src/protocol/LobbyCommandParser.cpp)
set(PROTOCOL_CLIENT_SOURCES src/protocol/StateDeserializer.cpp)

add_library(kfc_model STATIC ${MODEL_CORE_SOURCES})
target_include_directories(kfc_model PUBLIC "${KFC_INCLUDE}")

add_library(kfc_gamestate STATIC ${GAMESTATE_SOURCES})
target_link_libraries(kfc_gamestate PUBLIC kfc_model)
target_include_directories(kfc_gamestate PUBLIC "${KFC_INCLUDE}")

add_library(kfc_rules STATIC ${RULES_SOURCES})
target_link_libraries(kfc_rules PUBLIC kfc_model)
target_include_directories(kfc_rules PUBLIC "${KFC_INCLUDE}")

add_library(kfc_realtime STATIC ${REALTIME_SOURCES})
target_link_libraries(kfc_realtime PUBLIC kfc_model kfc_rules)
target_include_directories(kfc_realtime PUBLIC "${KFC_INCLUDE}")

add_library(kfc_engine STATIC ${ENGINE_CORE_SOURCES})
target_link_libraries(kfc_engine PUBLIC kfc_model kfc_gamestate kfc_rules kfc_realtime)
target_include_directories(kfc_engine PUBLIC "${KFC_INCLUDE}")

add_library(kfc_protocol_common STATIC ${PROTOCOL_COMMON_SOURCES})
target_link_libraries(kfc_protocol_common PUBLIC kfc_model)
target_include_directories(kfc_protocol_common PUBLIC "${KFC_INCLUDE}")

add_library(kfc_protocol_server STATIC ${PROTOCOL_SERVER_SOURCES})
target_link_libraries(kfc_protocol_server PUBLIC kfc_protocol_common kfc_engine)
target_include_directories(kfc_protocol_server PUBLIC "${KFC_INCLUDE}")

add_library(kfc_protocol_client STATIC ${PROTOCOL_CLIENT_SOURCES})
target_link_libraries(kfc_protocol_client PUBLIC kfc_protocol_common kfc_model)
target_include_directories(kfc_protocol_client PUBLIC "${KFC_INCLUDE}")
if(EXISTS "${JSON_DIR}/nlohmann/json.hpp")
    target_include_directories(kfc_protocol_client PRIVATE "${JSON_DIR}")
endif()

set(CONSOLE_IO_SOURCES
    src/io/BoardParser.cpp
    src/io/BoardPrinter.cpp
    src/input/BoardMapper.cpp
    src/input/Controller.cpp
    src/texttests/ScriptParser.cpp
    src/texttests/ScriptRunner.cpp
)

add_executable(KungFuChess
    src/main.cpp
    ${CONSOLE_IO_SOURCES}
)
target_link_libraries(KungFuChess PRIVATE kfc_engine)
target_include_directories(KungFuChess PRIVATE "${KFC_INCLUDE}" "${PROJECT_SOURCE_DIR}/tests")

set(GRAPHICS_STL_SOURCES
    src/graphics/AssetPaths.cpp
    src/graphics/BoardLayout.cpp
    src/graphics/FileBoardSource.cpp
    src/graphics/BoardLayoutLoader.cpp
    src/graphics/FileConfigSource.cpp
    src/graphics/GraphicsConfigLoader.cpp
)

add_executable(KungFuChessEngineTests
    tests/test_main.cpp
    tests/RuleEngineTest.cpp
    tests/RealTimeArbiterTest.cpp
    tests/GameEngineTest.cpp
    tests/BoardMapperTest.cpp
    tests/ControllerTest.cpp
    tests/BoardIOTest.cpp
    tests/GraphicsBoardLayoutTest.cpp
    tests/GraphicsConfigTest.cpp
    tests/GraphicsAssetPathsTest.cpp
    tests/MatchQueueTest.cpp
    tests/ConnectionRegistryTest.cpp
    tests/MatchCoordinatorTest.cpp
    tests/CommandParserTest.cpp
    tests/MoveHistorySubscriberTest.cpp
    tests/Step2RoutingPortsTest.cpp
    tests/SessionTicketServiceTest.cpp
    src/bus/GameEvent.cpp
    src/bus/MoveHistorySubscriber.cpp
    src/server/MatchQueue.cpp
    src/server/ConnectionRegistry.cpp
    src/server/MatchCoordinator.cpp
    src/server/redis/InMemoryRoutingStore.cpp
    src/server/redis/InMemoryMatchmakingQueue.cpp
    src/server/redis/InMemorySessionTicketStore.cpp
    src/server/redis/GameAllocator.cpp
    src/server/redis/SessionTicketService.cpp
    src/util/BlockingWorkQueue.cpp
    src/util/HmacSha256.cpp
    src/util/Env.cpp
    ${CONSOLE_IO_SOURCES}
    ${GRAPHICS_STL_SOURCES}
)
target_link_libraries(KungFuChessEngineTests PRIVATE
    kfc_engine
    kfc_protocol_common
)
target_include_directories(KungFuChessEngineTests PRIVATE
    "${KFC_INCLUDE}"
    "${PROJECT_SOURCE_DIR}/tests"
    "${PROJECT_SOURCE_DIR}/third_party/websocketpp"
)

enable_testing()
add_test(NAME KungFuChessEngineTests COMMAND KungFuChessEngineTests)

set(WEBSOCKETPP_DIR "${PROJECT_SOURCE_DIR}/third_party/websocketpp")
set(ASIO_DIR "${PROJECT_SOURCE_DIR}/third_party/asio/asio/include")
set(JSON_DIR "${PROJECT_SOURCE_DIR}/third_party/json/single_include")
set(BCRYPT_DIR "${PROJECT_SOURCE_DIR}/third_party/bcrypt")
set(HIREDIS_DIR "${PROJECT_SOURCE_DIR}/third_party/hiredis")

# Prefer env LIBPQ_ROOT / MSYS2 mingw64 when FindPostgreSQL needs a hint.
if(DEFINED ENV{LIBPQ_ROOT} AND NOT PostgreSQL_ROOT)
    set(PostgreSQL_ROOT "$ENV{LIBPQ_ROOT}")
elseif(EXISTS "C:/msys64/mingw64/include/libpq-fe.h" AND NOT PostgreSQL_ROOT)
    set(PostgreSQL_ROOT "C:/msys64/mingw64")
endif()

if(EXISTS "${WEBSOCKETPP_DIR}/websocketpp/server.hpp"
   AND EXISTS "${ASIO_DIR}/asio.hpp"
   AND EXISTS "${JSON_DIR}/nlohmann/json.hpp"
   AND EXISTS "${BCRYPT_DIR}/src/bcrypt.c"
   AND EXISTS "${HIREDIS_DIR}/hiredis.h")
    find_package(PostgreSQL REQUIRED)
    find_package(Threads REQUIRED)

    add_library(bcrypt_vendored STATIC
        "${BCRYPT_DIR}/src/bcrypt.c"
        "${BCRYPT_DIR}/src/crypt_blowfish.c"
        "${BCRYPT_DIR}/src/crypt_gensalt.c"
        "${BCRYPT_DIR}/src/wrapper.c"
    )
    target_include_directories(bcrypt_vendored PUBLIC
        "${BCRYPT_DIR}/include"
        "${BCRYPT_DIR}/include/bcrypt"
    )

    add_library(hiredis_vendored STATIC
        "${HIREDIS_DIR}/alloc.c"
        "${HIREDIS_DIR}/net.c"
        "${HIREDIS_DIR}/hiredis.c"
        "${HIREDIS_DIR}/async.c"
        "${HIREDIS_DIR}/sds.c"
        "${HIREDIS_DIR}/read.c"
        "${HIREDIS_DIR}/sockcompat.c"
    )
    target_include_directories(hiredis_vendored PUBLIC "${HIREDIS_DIR}")
    if(WIN32)
        target_compile_definitions(hiredis_vendored PRIVATE _WIN32_WINNT=0x0601)
    endif()

    add_executable(KungFuChessServer
        src/server_main.cpp
        src/server/WebSocketServer.cpp
        src/server/ClientNotifier.cpp
        src/server/ClientMessageRouter.cpp
        src/server/LocalLobbyActions.cpp
        src/server/RelayLobbyActions.cpp
        src/server/ConnectionRegistry.cpp
        src/server/MatchCoordinator.cpp
        src/server/RoomManager.cpp
        src/server/LocalRoomCommandRelay.cpp
        src/server/RedisRoomCommandRelay.cpp
        src/server/AuthSeatCommandBridge.cpp
        src/server/EdgeRoomUpdateBridge.cpp
        src/server/AuthControlBridge.cpp
        src/server/EdgeInboxBridge.cpp
        src/server/MatchQueue.cpp
        src/server/MatchRoom.cpp
        src/server/GameSession.cpp
        src/server/TrafficStats.cpp
        src/server/TickClock.cpp
        src/server/TrafficReporter.cpp
        src/server/CountingClientTransport.cpp
        src/server/CountingPublisher.cpp
        src/server/RoomUpdatePublisher.cpp
        src/server/WebSocketppTransport.cpp
        src/server/redis/InMemorySessionTicketStore.cpp
        src/server/redis/SessionTicketService.cpp
        src/server/redis/InMemoryRoutingStore.cpp
        src/server/redis/InMemoryMatchmakingQueue.cpp
        src/server/redis/GameAllocator.cpp
        src/server/redis/RedisClient.cpp
        src/server/redis/RedisSubscriber.cpp
        src/server/redis/RoomPubSubChannels.cpp
        src/server/redis/RoomPubSubEnvelopes.cpp
        src/server/redis/ControlPubSubEnvelopes.cpp
        src/server/redis/RedisRoutingStore.cpp
        src/server/redis/RedisSessionTicketStore.cpp
        src/server/redis/RedisMatchmakingQueue.cpp
        src/bus/EventBus.cpp
        src/bus/GameEvent.cpp
        src/bus/MoveLogSubscriber.cpp
        src/bus/SoundSubscriber.cpp
        src/bus/RatingSubscriber.cpp
        src/auth/PostgresUserRepository.cpp
        src/auth/UserService.cpp
        src/auth/AuthController.cpp
        src/auth/PasswordHasher.cpp
        src/auth/Elo.cpp
        src/io/BoardParser.cpp
        src/util/Logger.cpp
        src/util/Env.cpp
        src/util/HmacSha256.cpp
    )
    target_link_libraries(KungFuChessServer PRIVATE
        kfc_engine
        kfc_protocol_server
        bcrypt_vendored
        hiredis_vendored
        PostgreSQL::PostgreSQL
    )
    target_include_directories(KungFuChessServer PRIVATE
        "${KFC_INCLUDE}"
        ${WEBSOCKETPP_DIR}
        ${ASIO_DIR}
        ${JSON_DIR}
        ${BCRYPT_DIR}/include
        ${HIREDIS_DIR}
    )
    target_compile_definitions(KungFuChessServer PRIVATE
        ASIO_STANDALONE
        _WEBSOCKETPP_CPP11_STL_
        _WEBSOCKETPP_CPP11_THREAD_
    )
    if(WIN32)
        target_compile_definitions(KungFuChessServer PRIVATE _WIN32_WINNT=0x0601)
        target_link_libraries(KungFuChessServer PRIVATE ws2_32 wsock32 winmm advapi32)
    else()
        target_link_libraries(KungFuChessServer PRIVATE Threads::Threads)
    endif()

    add_executable(KungFuChessServerTests
        tests/test_main.cpp
        tests/FakeUserRepository.cpp
        tests/MatchRoomSoftDisconnectTest.cpp
        tests/RoomManagerWaitingTest.cpp
        tests/GameSessionWireTest.cpp
        tests/UserServiceAuthTest.cpp
        tests/PostgresUserRepositoryTest.cpp
        tests/LoggerTest.cpp
        tests/WebSocketServerSafetyNetTest.cpp
        tests/InternalErrorDeserializeTest.cpp
        tests/ResignLeaveClientTest.cpp
        tests/RedisStep2StoresTest.cpp
        tests/RedisPubSubTest.cpp
        tests/LocalRoomCommandRelayTest.cpp
        tests/RedisSeatRelayTest.cpp
        tests/TrafficStatsTest.cpp
        tests/ClientTrafficCountingTest.cpp
        tests/RedisTrafficCountingTest.cpp
        tests/TrafficReporterTest.cpp
        tests/TickClockTest.cpp
        tests/RoomClockTest.cpp
        tests/StateDurationTest.cpp
        tests/ViewExtrapolatorTest.cpp
        tests/RoomUpdatePublishTest.cpp
        tests/AuthControlDeliveryTest.cpp
        tests/WebSocketServerRoutingTest.cpp
        tests/LobbyCommandParserTest.cpp
        tests/ClientNotifierTest.cpp
        tests/LobbyActionsTest.cpp
        tests/ClientMessageRouterTest.cpp
        tests/WebSocketServerTestPeer.cpp
        src/server/WebSocketServer.cpp
        src/server/ClientNotifier.cpp
        src/server/ClientMessageRouter.cpp
        src/server/LocalLobbyActions.cpp
        src/server/RelayLobbyActions.cpp
        src/server/ConnectionRegistry.cpp
        src/server/MatchCoordinator.cpp
        src/server/RoomManager.cpp
        src/server/LocalRoomCommandRelay.cpp
        src/server/RedisRoomCommandRelay.cpp
        src/server/AuthSeatCommandBridge.cpp
        src/server/EdgeRoomUpdateBridge.cpp
        src/server/AuthControlBridge.cpp
        src/server/EdgeInboxBridge.cpp
        src/server/MatchRoom.cpp
        src/server/MatchQueue.cpp
        src/server/GameSession.cpp
        src/server/TrafficStats.cpp
        src/server/TickClock.cpp
        src/server/TrafficReporter.cpp
        src/server/CountingClientTransport.cpp
        src/server/CountingPublisher.cpp
        src/server/RoomUpdatePublisher.cpp
        src/server/WebSocketppTransport.cpp
        src/server/redis/InMemorySessionTicketStore.cpp
        src/server/redis/SessionTicketService.cpp
        src/server/redis/InMemoryRoutingStore.cpp
        src/server/redis/InMemoryMatchmakingQueue.cpp
        src/server/redis/GameAllocator.cpp
        src/server/redis/RedisClient.cpp
        src/server/redis/RedisSubscriber.cpp
        src/server/redis/RoomPubSubChannels.cpp
        src/server/redis/RoomPubSubEnvelopes.cpp
        src/server/redis/ControlPubSubEnvelopes.cpp
        src/server/redis/RedisRoutingStore.cpp
        src/server/redis/RedisSessionTicketStore.cpp
        src/server/redis/RedisMatchmakingQueue.cpp
        src/bus/EventBus.cpp
        src/bus/GameEvent.cpp
        src/bus/MoveLogSubscriber.cpp
        src/bus/SoundSubscriber.cpp
        src/bus/RatingSubscriber.cpp
        src/auth/PostgresUserRepository.cpp
        src/auth/UserService.cpp
        src/auth/AuthController.cpp
        src/auth/PasswordHasher.cpp
        src/auth/Elo.cpp
        src/io/BoardParser.cpp
        src/util/Logger.cpp
        src/util/Env.cpp
        src/util/HmacSha256.cpp
        src/client/InboundMessageQueue.cpp
        src/client/RemoteStateSource.cpp
        src/client/ViewExtrapolator.cpp
        src/client/WebSocketClient.cpp
    )
    target_link_libraries(KungFuChessServerTests PRIVATE
        kfc_engine
        kfc_protocol_server
        kfc_protocol_client
        bcrypt_vendored
        hiredis_vendored
        PostgreSQL::PostgreSQL
    )
    target_include_directories(KungFuChessServerTests PRIVATE
        "${KFC_INCLUDE}"
        "${PROJECT_SOURCE_DIR}/tests"
        ${WEBSOCKETPP_DIR}
        ${ASIO_DIR}
        ${JSON_DIR}
        ${BCRYPT_DIR}/include
        ${HIREDIS_DIR}
    )
    target_compile_definitions(KungFuChessServerTests PRIVATE
        ASIO_STANDALONE
        _WEBSOCKETPP_CPP11_STL_
        _WEBSOCKETPP_CPP11_THREAD_
        KUNGFU_SERVER_TEST
    )
    if(WIN32)
        target_compile_definitions(KungFuChessServerTests PRIVATE _WIN32_WINNT=0x0601)
        target_link_libraries(KungFuChessServerTests PRIVATE ws2_32 wsock32 winmm advapi32)
    else()
        target_link_libraries(KungFuChessServerTests PRIVATE Threads::Threads)
    endif()
    add_test(NAME KungFuChessServerTests COMMAND KungFuChessServerTests)
else()
    message(STATUS "Server third_party deps missing - skipping KungFuChessServer (see README)")
endif()

set(OPENCV_DIR "${PROJECT_SOURCE_DIR}/OpenCV_451" CACHE PATH "Bundled OpenCV root")

if(EXISTS "${OPENCV_DIR}/include")
    set(GRAPHICS_CLIENT_CORE_SOURCES
        src/client_main.cpp
        src/client/ClientApplication.cpp
        src/view/Img.cpp
        src/view/Renderer.cpp
        src/graphics/Animation.cpp
        src/graphics/AnimationLoader.cpp
        src/graphics/AnimationCache.cpp
        src/graphics/PieceVisual.cpp
        src/graphics/GraphicsConfigLoader.cpp
        src/graphics/AssetPaths.cpp
        src/graphics/BoardLayout.cpp
        src/graphics/FileFrameSource.cpp
        src/graphics/FileBoardSource.cpp
        src/graphics/FileConfigSource.cpp
        src/graphics/BoardLayoutLoader.cpp
        src/graphics/IBoardInput.cpp
        src/graphics/IFrameSideEffects.cpp
        src/input/BoardMapper.cpp
        src/client/InboundMessageQueue.cpp
        src/client/WebSocketClient.cpp
        src/client/SessionBootstrap.cpp
        src/client/RemoteStateSource.cpp
        src/client/ViewExtrapolator.cpp
        src/client/RemoteBoardInput.cpp
        src/client/IMatchmaker.cpp
        src/client/RoomDialog.cpp
        src/client/InternalErrorDialog.cpp
        src/client/ResignConfirmDialog.cpp
        src/bus/EventBus.cpp
        src/bus/GameEvent.cpp
        src/bus/SoundSubscriber.cpp
        src/bus/MoveHistorySubscriber.cpp
        src/util/Logger.cpp
        src/util/Env.cpp
    )

    add_executable(KungFuChessGraphics ${GRAPHICS_CLIENT_CORE_SOURCES})
    target_link_libraries(KungFuChessGraphics PRIVATE
        kfc_rules
        kfc_protocol_common
        kfc_protocol_client
    )
    target_include_directories(KungFuChessGraphics PRIVATE
        "${KFC_INCLUDE}"
        "${OPENCV_DIR}/include"
        "${WEBSOCKETPP_DIR}"
        "${ASIO_DIR}"
        "${JSON_DIR}"
    )
    target_compile_definitions(KungFuChessGraphics PRIVATE
        ASIO_STANDALONE
        _WEBSOCKETPP_CPP11_STL_
        _WEBSOCKETPP_CPP11_THREAD_
    )
    if(WIN32)
        target_compile_definitions(KungFuChessGraphics PRIVATE _WIN32_WINNT=0x0601)
    endif()
    target_link_directories(KungFuChessGraphics PRIVATE "${OPENCV_DIR}/bin")
    target_link_libraries(KungFuChessGraphics
        $<$<CONFIG:Debug>:${OPENCV_DIR}/bin/opencv_world451d.lib>
        $<$<NOT:$<CONFIG:Debug>>:${OPENCV_DIR}/bin/opencv_world451.lib>
    )
    if(WIN32)
        target_link_libraries(KungFuChessGraphics PRIVATE winmm ws2_32 wsock32)
        add_custom_command(TARGET KungFuChessGraphics POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<$<CONFIG:Debug>:${OPENCV_DIR}/bin/opencv_world451d.dll>"
                "$<$<NOT:$<CONFIG:Debug>>:${OPENCV_DIR}/bin/opencv_world451.dll>"
                "$<TARGET_FILE_DIR:KungFuChessGraphics>")
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(KungFuChessGraphics PRIVATE Threads::Threads)
    endif()

    set(GRAPHICS_TEST_SOURCES
        tests/test_main.cpp
        tests/GraphicsAnimationTest.cpp
        tests/GraphicsAnimationCacheTest.cpp
        tests/GraphicsPieceVisualTest.cpp
        tests/GraphicsImgTest.cpp
        tests/GraphicsRendererTest.cpp
        tests/GraphicsFileFrameSourceTest.cpp
        src/view/Img.cpp
        src/view/Renderer.cpp
        src/graphics/Animation.cpp
        src/graphics/AnimationLoader.cpp
        src/graphics/AnimationCache.cpp
        src/graphics/PieceVisual.cpp
        src/graphics/GraphicsConfigLoader.cpp
        src/graphics/AssetPaths.cpp
        src/graphics/BoardLayout.cpp
        src/graphics/FileFrameSource.cpp
        src/graphics/FileBoardSource.cpp
        src/graphics/FileConfigSource.cpp
        src/graphics/BoardLayoutLoader.cpp
        src/graphics/GraphicsConfigLoader.cpp
        ${MODEL_CORE_SOURCES}
        ${RULES_SOURCES}
        src/input/BoardMapper.cpp
    )
    add_executable(KungFuChessGraphicsTests ${GRAPHICS_TEST_SOURCES})
    target_include_directories(KungFuChessGraphicsTests PRIVATE
        "${KFC_INCLUDE}"
        "${PROJECT_SOURCE_DIR}/tests"
        "${OPENCV_DIR}/include"
    )
    target_link_directories(KungFuChessGraphicsTests PRIVATE "${OPENCV_DIR}/bin")
    target_link_libraries(KungFuChessGraphicsTests
        kfc_rules
        $<$<CONFIG:Debug>:${OPENCV_DIR}/bin/opencv_world451d.lib>
        $<$<NOT:$<CONFIG:Debug>>:${OPENCV_DIR}/bin/opencv_world451.lib>
    )
    if(WIN32)
        add_custom_command(TARGET KungFuChessGraphicsTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<$<CONFIG:Debug>:${OPENCV_DIR}/bin/opencv_world451d.dll>"
                "$<$<NOT:$<CONFIG:Debug>>:${OPENCV_DIR}/bin/opencv_world451.dll>"
                "$<TARGET_FILE_DIR:KungFuChessGraphicsTests>")
    endif()
    add_test(NAME KungFuChessGraphicsTests COMMAND KungFuChessGraphicsTests)
else()
    message(STATUS "OpenCV_451 not found at ${OPENCV_DIR} - skipping KungFuChessGraphics target")
endif()
