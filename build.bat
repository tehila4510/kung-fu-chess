@echo off
setlocal EnableDelayedExpansion

set GPP=C:\msys64\mingw64\bin\g++.exe
if not exist "%GPP%" (
    where g++ >nul 2>&1
    if errorlevel 1 (
        echo g++ not found. Install MSYS2/MinGW or add g++ to PATH.
        exit /b 1
    )
    set GPP=g++
)

if not exist build mkdir build

set COMMON_FLAGS=-std=c++17 -Iinclude -Itests -Wall -Wextra -Wpedantic

rem --- Shared source lists (single source of truth) ---------------------------
set MODEL_CORE_SOURCES=src\model\Cell.cpp src\model\Board.cpp src\model\Piece.cpp src\model\Position.cpp
set GAMESTATE_SOURCES=src\model\GameState.cpp
set RULES_SOURCES=src\rules\PieceRules.cpp src\rules\RuleEngine.cpp
set REALTIME_SOURCES=src\realtime\RealTimeArbiter.cpp
set ENGINE_CORE_SOURCES=src\engine\GameEngine.cpp
set PROTOCOL_COMMON=src\protocol\Algebraic.cpp src\protocol\CommandParser.cpp
set PROTOCOL_SERVER=src\protocol\StateSerializer.cpp src\protocol\LobbyCommandParser.cpp
set PROTOCOL_CLIENT=src\protocol\StateDeserializer.cpp
set CONSOLE_IO_SOURCES=src\io\BoardParser.cpp src\io\BoardPrinter.cpp src\input\BoardMapper.cpp src\input\Controller.cpp src\texttests\ScriptParser.cpp src\texttests\ScriptRunner.cpp
set ENGINE_SOURCES=%MODEL_CORE_SOURCES% %GAMESTATE_SOURCES% %RULES_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES% %CONSOLE_IO_SOURCES%
set ENGINE_SERVER_SOURCES=%MODEL_CORE_SOURCES% %GAMESTATE_SOURCES% %RULES_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES% src\io\BoardParser.cpp
set GRAPHICS_STL_SOURCES=src\graphics\AssetPaths.cpp src\graphics\BoardLayout.cpp src\graphics\FileBoardSource.cpp src\graphics\BoardLayoutLoader.cpp src\graphics\FileConfigSource.cpp src\graphics\GraphicsConfigLoader.cpp
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

rem Build MinGW static lib for model+rules (linked by server/console/tests).
call :build_kfc_rules_lib
if errorlevel 1 exit /b 1

if /i "%~1"=="server" goto do_server
if /i "%~1"=="server-test" goto do_server_test
if /i "%~1"=="test" goto do_test
if /i "%~1"=="graphics-test" goto do_graphics_test
if /i "%~1"=="graphics" goto do_graphics
goto do_console

:build_kfc_rules_lib
if exist build\libkfc_rules.a exit /b 0
echo Building libkfc_rules.a...
"%GPP%" -std=c++17 -Iinclude -c src\model\Cell.cpp -o build\kfc_cell.o
if errorlevel 1 exit /b 1
"%GPP%" -std=c++17 -Iinclude -c src\model\Board.cpp -o build\kfc_board.o
if errorlevel 1 exit /b 1
"%GPP%" -std=c++17 -Iinclude -c src\model\Piece.cpp -o build\kfc_piece.o
if errorlevel 1 exit /b 1
"%GPP%" -std=c++17 -Iinclude -c src\model\Position.cpp -o build\kfc_position.o
if errorlevel 1 exit /b 1
"%GPP%" -std=c++17 -Iinclude -c src\rules\PieceRules.cpp -o build\kfc_piecerules.o
if errorlevel 1 exit /b 1
"%GPP%" -std=c++17 -Iinclude -c src\rules\RuleEngine.cpp -o build\kfc_ruleengine.o
if errorlevel 1 exit /b 1
set AR=%GPP:g++.exe=ar.exe%
if not exist "!AR!" set AR=ar
"!AR!" rcs build\libkfc_rules.a build\kfc_cell.o build\kfc_board.o build\kfc_piece.o build\kfc_position.o build\kfc_piecerules.o build\kfc_ruleengine.o
if errorlevel 1 exit /b 1
exit /b 0

:do_server
    if not exist third_party\websocketpp\websocketpp\server.hpp (
        echo ERROR: third_party\websocketpp not found.
        echo Run the clone commands from README.md "Server dependencies" section.
        exit /b 1
    )
    if not exist third_party\asio\asio\include\asio.hpp (
        echo ERROR: third_party\asio not found ^(need tag asio-1-28-0 layout^).
        echo Run the clone commands from README.md "Server dependencies" section.
        exit /b 1
    )
    if not exist third_party\json\single_include\nlohmann\json.hpp (
        echo ERROR: third_party\json not found.
        echo Run the clone commands from README.md "Server dependencies" section.
        exit /b 1
    )
    if not exist third_party\bcrypt\src\bcrypt.c (
        echo ERROR: third_party\bcrypt not found.
        echo Run the clone/copy commands from README.md "Server dependencies" section.
        exit /b 1
    )
    if not exist third_party\hiredis\hiredis.h (
        echo ERROR: third_party\hiredis not found.
        echo Run: git clone --depth 1 https://github.com/redis/hiredis.git third_party/hiredis
        exit /b 1
    )

    if defined LIBPQ_ROOT (
        set "LIBPQ_HOME=!LIBPQ_ROOT!"
    ) else if exist "C:\msys64\mingw64\include\libpq-fe.h" (
        set "LIBPQ_HOME=C:\msys64\mingw64"
    ) else (
        echo ERROR: libpq not found. Set LIBPQ_ROOT to a PostgreSQL client prefix
        echo ^(include\libpq-fe.h and lib\libpq*^), or install MSYS2 package
        echo mingw-w64-x86_64-postgresql ^(default look path: C:\msys64\mingw64^).
        exit /b 1
    )
    if not exist "!LIBPQ_HOME!\include\libpq-fe.h" (
        echo ERROR: libpq-fe.h not found under !LIBPQ_HOME!\include
        exit /b 1
    )

    set GCC=%GPP:g++.exe=gcc.exe%
    if not exist "!GCC!" (
        where gcc >nul 2>&1
        if errorlevel 1 (
            echo gcc not found. Needed to compile bcrypt C sources.
            exit /b 1
        )
        set GCC=gcc
    )

    echo Compiling bcrypt...
    "!GCC!" -c third_party\bcrypt\src\bcrypt.c -o build\bcrypt.o -O2 -Ithird_party\bcrypt\include
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\bcrypt\src\crypt_blowfish.c -o build\crypt_blowfish.o -O2 -Ithird_party\bcrypt\include
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\bcrypt\src\crypt_gensalt.c -o build\crypt_gensalt.o -O2 -Ithird_party\bcrypt\include
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\bcrypt\src\wrapper.c -o build\bcrypt_wrapper.o -O2 -Ithird_party\bcrypt\include
    if errorlevel 1 exit /b 1

    echo Compiling hiredis...
    "!GCC!" -c third_party\hiredis\alloc.c -o build\hiredis_alloc.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\net.c -o build\hiredis_net.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\hiredis.c -o build\hiredis_hiredis.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\async.c -o build\hiredis_async.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\sds.c -o build\hiredis_sds.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\read.c -o build\hiredis_read.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\sockcompat.c -o build\hiredis_sockcompat.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1

    set SERVER_SOURCES=src\server_main.cpp src\server\WebSocketServer.cpp src\server\ClientNotifier.cpp src\server\ClientMessageRouter.cpp src\server\LocalLobbyActions.cpp src\server\RelayLobbyActions.cpp src\server\ConnectionRegistry.cpp src\server\MatchCoordinator.cpp src\server\RoomManager.cpp src\server\LocalRoomCommandRelay.cpp src\server\RedisRoomCommandRelay.cpp src\server\AuthSeatCommandBridge.cpp src\server\EdgeRoomUpdateBridge.cpp src\server\AuthControlBridge.cpp src\server\EdgeInboxBridge.cpp src\server\MatchQueue.cpp src\server\MatchRoom.cpp src\server\GameSession.cpp src\server\TrafficStats.cpp src\server\TickClock.cpp src\server\TrafficReporter.cpp src\server\CountingClientTransport.cpp src\server\CountingPublisher.cpp src\server\RoomUpdatePublisher.cpp src\server\WebSocketppTransport.cpp src\server\redis\InMemorySessionTicketStore.cpp src\server\redis\SessionTicketService.cpp src\server\redis\InMemoryRoutingStore.cpp src\server\redis\InMemoryMatchmakingQueue.cpp src\server\redis\GameAllocator.cpp src\server\redis\RedisClient.cpp src\server\redis\RedisSubscriber.cpp src\server\redis\RoomPubSubChannels.cpp src\server\redis\RoomPubSubEnvelopes.cpp src\server\redis\ControlPubSubEnvelopes.cpp src\server\redis\RedisRoutingStore.cpp src\server\redis\RedisSessionTicketStore.cpp src\server\redis\RedisMatchmakingQueue.cpp src\bus\EventBus.cpp src\bus\GameEvent.cpp src\bus\MoveLogSubscriber.cpp src\bus\SoundSubscriber.cpp src\bus\RatingSubscriber.cpp src\auth\PostgresUserRepository.cpp src\auth\UserService.cpp src\auth\AuthController.cpp src\auth\PasswordHasher.cpp src\auth\Elo.cpp %PROTOCOL_COMMON% %PROTOCOL_SERVER% %GAMESTATE_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES% src\io\BoardParser.cpp src\util\Logger.cpp src\util\Env.cpp src\util\HmacSha256.cpp
    set SERVER_FLAGS=-std=c++17 -Iinclude -Ithird_party\websocketpp -Ithird_party\asio\asio\include -Ithird_party\json\single_include -Ithird_party\bcrypt\include -Ithird_party\hiredis -I"!LIBPQ_HOME!\include" -DASIO_STANDALONE -D_WEBSOCKETPP_CPP11_STL_ -D_WEBSOCKETPP_CPP11_THREAD_ -D_WIN32_WINNT=0x0601 -Wall -Wextra -Wpedantic
    "%GPP%" !SERVER_FLAGS! !SERVER_SOURCES! build\libkfc_rules.a build\bcrypt.o build\crypt_blowfish.o build\crypt_gensalt.o build\bcrypt_wrapper.o build\hiredis_alloc.o build\hiredis_net.o build\hiredis_hiredis.o build\hiredis_async.o build\hiredis_sds.o build\hiredis_read.o build\hiredis_sockcompat.o -o build\KungFuChessServer.exe -L"!LIBPQ_HOME!\lib" -lpq -lws2_32 -lwsock32 -lwinmm -ladvapi32
    if errorlevel 1 exit /b 1
    echo Built: build\KungFuChessServer.exe
    echo Listening on ws://localhost:9002 — press Ctrl+C to stop.
    echo Requires Redis at REDIS_URL ^(default redis://127.0.0.1:6379^) and SESSION_TICKET_SECRET.
    echo.
    set "PATH=!LIBPQ_HOME!\bin;!PATH!"
    build\KungFuChessServer.exe
    exit /b %errorlevel%

:do_server_test
    if not exist third_party\websocketpp\websocketpp\server.hpp (
        echo ERROR: third_party\websocketpp not found.
        exit /b 1
    )
    if not exist third_party\asio\asio\include\asio.hpp (
        echo ERROR: third_party\asio not found.
        exit /b 1
    )
    if not exist third_party\json\single_include\nlohmann\json.hpp (
        echo ERROR: third_party\json not found.
        exit /b 1
    )
    if not exist third_party\bcrypt\src\bcrypt.c (
        echo ERROR: third_party\bcrypt not found.
        exit /b 1
    )
    if not exist third_party\hiredis\hiredis.h (
        echo ERROR: third_party\hiredis not found.
        echo Run: git clone --depth 1 https://github.com/redis/hiredis.git third_party/hiredis
        exit /b 1
    )

    if defined LIBPQ_ROOT (
        set "LIBPQ_HOME=!LIBPQ_ROOT!"
    ) else if exist "C:\msys64\mingw64\include\libpq-fe.h" (
        set "LIBPQ_HOME=C:\msys64\mingw64"
    ) else (
        echo ERROR: libpq not found. Set LIBPQ_ROOT to a PostgreSQL client prefix
        echo ^(include\libpq-fe.h and lib\libpq*^), or install MSYS2 package
        echo mingw-w64-x86_64-postgresql ^(default look path: C:\msys64\mingw64^).
        exit /b 1
    )
    if not exist "!LIBPQ_HOME!\include\libpq-fe.h" (
        echo ERROR: libpq-fe.h not found under !LIBPQ_HOME!\include
        exit /b 1
    )

    set GCC=%GPP:g++.exe=gcc.exe%
    if not exist "!GCC!" (
        where gcc >nul 2>&1
        if errorlevel 1 (
            echo gcc not found. Needed to compile bcrypt C sources.
            exit /b 1
        )
        set GCC=gcc
    )

    if not exist build\bcrypt.o (
        echo Compiling bcrypt...
        "!GCC!" -c third_party\bcrypt\src\bcrypt.c -o build\bcrypt.o -O2 -Ithird_party\bcrypt\include
        if errorlevel 1 exit /b 1
        "!GCC!" -c third_party\bcrypt\src\crypt_blowfish.c -o build\crypt_blowfish.o -O2 -Ithird_party\bcrypt\include
        if errorlevel 1 exit /b 1
        "!GCC!" -c third_party\bcrypt\src\crypt_gensalt.c -o build\crypt_gensalt.o -O2 -Ithird_party\bcrypt\include
        if errorlevel 1 exit /b 1
        "!GCC!" -c third_party\bcrypt\src\wrapper.c -o build\bcrypt_wrapper.o -O2 -Ithird_party\bcrypt\include
        if errorlevel 1 exit /b 1
    )

    echo Compiling hiredis...
    "!GCC!" -c third_party\hiredis\alloc.c -o build\hiredis_alloc.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\net.c -o build\hiredis_net.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\hiredis.c -o build\hiredis_hiredis.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\async.c -o build\hiredis_async.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\sds.c -o build\hiredis_sds.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\read.c -o build\hiredis_read.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1
    "!GCC!" -c third_party\hiredis\sockcompat.c -o build\hiredis_sockcompat.o -O2 -Ithird_party\hiredis -D_WIN32_WINNT=0x0601
    if errorlevel 1 exit /b 1

    set SERVER_TEST_SOURCES=tests\test_main.cpp tests\FakeUserRepository.cpp tests\MatchRoomSoftDisconnectTest.cpp tests\RoomManagerWaitingTest.cpp tests\GameSessionWireTest.cpp tests\UserServiceAuthTest.cpp tests\PostgresUserRepositoryTest.cpp tests\LoggerTest.cpp tests\WebSocketServerSafetyNetTest.cpp tests\InternalErrorDeserializeTest.cpp tests\ResignLeaveClientTest.cpp tests\RedisStep2StoresTest.cpp tests\RedisPubSubTest.cpp tests\LocalRoomCommandRelayTest.cpp tests\RedisSeatRelayTest.cpp tests\TrafficStatsTest.cpp tests\ClientTrafficCountingTest.cpp tests\RedisTrafficCountingTest.cpp tests\TrafficReporterTest.cpp tests\TickClockTest.cpp tests\RoomClockTest.cpp tests\StateDurationTest.cpp tests\ViewExtrapolatorTest.cpp tests\RoomUpdatePublishTest.cpp tests\AuthControlDeliveryTest.cpp tests\WebSocketServerRoutingTest.cpp tests\LobbyCommandParserTest.cpp tests\ClientNotifierTest.cpp tests\LobbyActionsTest.cpp tests\ClientMessageRouterTest.cpp tests\WebSocketServerTestPeer.cpp src\server\WebSocketServer.cpp src\server\ClientNotifier.cpp src\server\ClientMessageRouter.cpp src\server\LocalLobbyActions.cpp src\server\RelayLobbyActions.cpp src\server\ConnectionRegistry.cpp src\server\MatchCoordinator.cpp src\server\RoomManager.cpp src\server\LocalRoomCommandRelay.cpp src\server\RedisRoomCommandRelay.cpp src\server\AuthSeatCommandBridge.cpp src\server\EdgeRoomUpdateBridge.cpp src\server\AuthControlBridge.cpp src\server\EdgeInboxBridge.cpp src\server\MatchRoom.cpp src\server\MatchQueue.cpp src\server\GameSession.cpp src\server\TrafficStats.cpp src\server\TickClock.cpp src\server\TrafficReporter.cpp src\server\CountingClientTransport.cpp src\server\CountingPublisher.cpp src\server\RoomUpdatePublisher.cpp src\server\WebSocketppTransport.cpp src\server\redis\InMemorySessionTicketStore.cpp src\server\redis\SessionTicketService.cpp src\server\redis\InMemoryRoutingStore.cpp src\server\redis\InMemoryMatchmakingQueue.cpp src\server\redis\GameAllocator.cpp src\server\redis\RedisClient.cpp src\server\redis\RedisSubscriber.cpp src\server\redis\RoomPubSubChannels.cpp src\server\redis\RoomPubSubEnvelopes.cpp src\server\redis\ControlPubSubEnvelopes.cpp src\server\redis\RedisRoutingStore.cpp src\server\redis\RedisSessionTicketStore.cpp src\server\redis\RedisMatchmakingQueue.cpp src\bus\EventBus.cpp src\bus\GameEvent.cpp src\bus\MoveLogSubscriber.cpp src\bus\SoundSubscriber.cpp src\bus\RatingSubscriber.cpp src\auth\PostgresUserRepository.cpp src\auth\UserService.cpp src\auth\AuthController.cpp src\auth\PasswordHasher.cpp src\auth\Elo.cpp %PROTOCOL_COMMON% %PROTOCOL_SERVER% %PROTOCOL_CLIENT% %GAMESTATE_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES% src\io\BoardParser.cpp src\util\Logger.cpp src\util\Env.cpp src\util\HmacSha256.cpp src\client\InboundMessageQueue.cpp src\client\RemoteStateSource.cpp src\client\ViewExtrapolator.cpp src\client\WebSocketClient.cpp
    set SERVER_TEST_FLAGS=-std=c++17 -Iinclude -Itests -Ithird_party\websocketpp -Ithird_party\asio\asio\include -Ithird_party\json\single_include -Ithird_party\bcrypt\include -Ithird_party\hiredis -I"!LIBPQ_HOME!\include" -DASIO_STANDALONE -D_WEBSOCKETPP_CPP11_STL_ -D_WEBSOCKETPP_CPP11_THREAD_ -D_WIN32_WINNT=0x0601 -DKUNGFU_SERVER_TEST -Wall -Wextra -Wpedantic
    "%GPP%" !SERVER_TEST_FLAGS! !SERVER_TEST_SOURCES! build\libkfc_rules.a build\bcrypt.o build\crypt_blowfish.o build\crypt_gensalt.o build\bcrypt_wrapper.o build\hiredis_alloc.o build\hiredis_net.o build\hiredis_hiredis.o build\hiredis_async.o build\hiredis_sds.o build\hiredis_read.o build\hiredis_sockcompat.o -o build\KungFuChessServerTests.exe -L"!LIBPQ_HOME!\lib" -lpq -lws2_32 -lwsock32 -lwinmm -ladvapi32
    if errorlevel 1 exit /b 1
    echo Built: build\KungFuChessServerTests.exe
    echo.
    set "PATH=!LIBPQ_HOME!\bin;!PATH!"
    build\KungFuChessServerTests.exe
    exit /b %errorlevel%

:do_test
    set ENGINE_TEST_SOURCES=tests\test_main.cpp tests\RuleEngineTest.cpp tests\RealTimeArbiterTest.cpp tests\GameEngineTest.cpp tests\BoardMapperTest.cpp tests\ControllerTest.cpp tests\BoardIOTest.cpp tests\GraphicsBoardLayoutTest.cpp tests\GraphicsConfigTest.cpp tests\GraphicsAssetPathsTest.cpp tests\MatchQueueTest.cpp tests\ConnectionRegistryTest.cpp tests\MatchCoordinatorTest.cpp tests\CommandParserTest.cpp tests\MoveHistorySubscriberTest.cpp tests\Step2RoutingPortsTest.cpp tests\SessionTicketServiceTest.cpp src\bus\GameEvent.cpp src\bus\MoveHistorySubscriber.cpp %PROTOCOL_COMMON% src\server\MatchQueue.cpp src\server\ConnectionRegistry.cpp src\server\MatchCoordinator.cpp src\server\redis\InMemoryRoutingStore.cpp src\server\redis\InMemoryMatchmakingQueue.cpp src\server\redis\InMemorySessionTicketStore.cpp src\server\redis\GameAllocator.cpp src\server\redis\SessionTicketService.cpp src\util\BlockingWorkQueue.cpp src\util\HmacSha256.cpp src\util\Env.cpp %CONSOLE_IO_SOURCES% %GAMESTATE_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES%
    "%GPP%" %COMMON_FLAGS% -Ithird_party\websocketpp !ENGINE_TEST_SOURCES! %GRAPHICS_STL_SOURCES% build\libkfc_rules.a -o build\KungFuChessEngineTests.exe
    if errorlevel 1 exit /b 1
    echo Built: build\KungFuChessEngineTests.exe
    echo.
    build\KungFuChessEngineTests.exe
    exit /b %errorlevel%

:do_graphics_test
    set OPENCV_INC=OpenCV_451\include
    set OPENCV_BIN=OpenCV_451\bin

    if not exist "!OPENCV_INC!\opencv2\opencv.hpp" (
        echo ERROR: OpenCV headers not found at !OPENCV_INC!
        exit /b 1
    )
    if not exist "!OPENCV_BIN!\opencv_world451.lib" (
        echo ERROR: OpenCV library not found at !OPENCV_BIN!\opencv_world451.lib
        exit /b 1
    )

    set VCVARS=
    if exist "%VSWHERE%" (
        for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set VSINSTALL=%%i
        if defined VSINSTALL (
            if exist "!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat" set VCVARS=!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat
        )
    )
    if not defined VCVARS (
        echo ERROR: Visual Studio C++ toolchain not found.
        echo OpenCV_451 from the course starter requires MSVC ^(cl.exe^), not MinGW g++.
        exit /b 1
    )

    call "!VCVARS!"
    set GRAPHICS_TEST_SOURCES=tests\test_main.cpp tests\GraphicsAnimationTest.cpp tests\GraphicsAnimationCacheTest.cpp tests\GraphicsPieceVisualTest.cpp tests\GraphicsImgTest.cpp tests\GraphicsRendererTest.cpp tests\GraphicsFileFrameSourceTest.cpp src\view\Img.cpp src\view\Renderer.cpp src\graphics\Animation.cpp src\graphics\AnimationLoader.cpp src\graphics\AnimationCache.cpp src\graphics\PieceVisual.cpp src\graphics\AssetPaths.cpp src\graphics\BoardLayout.cpp src\graphics\FileFrameSource.cpp src\graphics\FileBoardSource.cpp src\graphics\FileConfigSource.cpp src\graphics\BoardLayoutLoader.cpp src\graphics\GraphicsConfigLoader.cpp %MODEL_CORE_SOURCES% %RULES_SOURCES% src\input\BoardMapper.cpp
    set GRAPHICS_TEST_INCLUDES=/Iinclude /Itests /I!OPENCV_INC!
    cl /nologo /EHsc /std:c++17 !GRAPHICS_TEST_INCLUDES! /Fo:build\ !GRAPHICS_TEST_SOURCES! /Fe:build\KungFuChessGraphicsTests.exe /link /LIBPATH:!OPENCV_BIN! opencv_world451.lib user32.lib gdi32.lib
    if errorlevel 1 exit /b 1
    copy /Y "!OPENCV_BIN!\opencv_world451.dll" build\ >nul
    echo Built: build\KungFuChessGraphicsTests.exe
    echo.
    build\KungFuChessGraphicsTests.exe
    exit /b %errorlevel%

:do_graphics
    set OPENCV_INC=OpenCV_451\include
    set OPENCV_BIN=OpenCV_451\bin

    if not exist "!OPENCV_INC!\opencv2\opencv.hpp" (
        echo ERROR: OpenCV headers not found at !OPENCV_INC!
        echo Make sure OpenCV_451 is in the project root with include\ and bin\ folders.
        exit /b 1
    )
    if not exist "!OPENCV_BIN!\opencv_world451.lib" (
        echo ERROR: OpenCV library not found at !OPENCV_BIN!\opencv_world451.lib
        echo Download the full OpenCV_451 bundle from the course starter ^(include + bin^).
        exit /b 1
    )

    set VCVARS=
    if exist "%VSWHERE%" (
        for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set VSINSTALL=%%i
        if defined VSINSTALL (
            if exist "!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat" set VCVARS=!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat
        )
    )
    if not defined VCVARS (
        echo ERROR: Visual Studio C++ toolchain not found.
        echo OpenCV_451 from the course starter requires MSVC ^(cl.exe^), not MinGW g++.
        echo Install "Desktop development with C++" in Visual Studio, then run: build.bat graphics
        exit /b 1
    )

    call "!VCVARS!"
    if not exist third_party\websocketpp\websocketpp\client.hpp (
        echo ERROR: third_party\websocketpp not found.
        echo Clone deps first — see README ^(same deps as server target^).
        exit /b 1
    )
    if not exist third_party\asio\asio\include\asio.hpp (
        echo ERROR: third_party\asio not found.
        exit /b 1
    )
    if not exist third_party\json\single_include\nlohmann\json.hpp (
        echo ERROR: third_party\json not found.
        exit /b 1
    )

    set GRAPHICS_CLIENT_CORE=src\client_main.cpp src\client\ClientApplication.cpp src\view\Img.cpp src\view\Renderer.cpp src\graphics\Animation.cpp src\graphics\AnimationLoader.cpp src\graphics\AnimationCache.cpp src\graphics\PieceVisual.cpp src\graphics\GraphicsConfigLoader.cpp src\graphics\AssetPaths.cpp src\graphics\BoardLayout.cpp src\graphics\FileFrameSource.cpp src\graphics\FileBoardSource.cpp src\graphics\FileConfigSource.cpp src\graphics\BoardLayoutLoader.cpp src\graphics\IBoardInput.cpp src\graphics\IFrameSideEffects.cpp src\input\BoardMapper.cpp src\client\InboundMessageQueue.cpp src\client\WebSocketClient.cpp src\client\SessionBootstrap.cpp src\client\RemoteStateSource.cpp src\client\ViewExtrapolator.cpp src\client\RemoteBoardInput.cpp src\client\IMatchmaker.cpp src\client\RoomDialog.cpp src\client\InternalErrorDialog.cpp src\client\ResignConfirmDialog.cpp src\bus\EventBus.cpp src\bus\GameEvent.cpp src\bus\SoundSubscriber.cpp src\bus\MoveHistorySubscriber.cpp src\util\Logger.cpp src\util\Env.cpp
    set GRAPHICS_CLIENT_MODEL=%MODEL_CORE_SOURCES% %RULES_SOURCES%
    set GRAPHICS_CLIENT_PROTOCOL=%PROTOCOL_COMMON% %PROTOCOL_CLIENT%
    set GRAPHICS_SOURCES=!GRAPHICS_CLIENT_CORE! !GRAPHICS_CLIENT_MODEL! !GRAPHICS_CLIENT_PROTOCOL!
    set GRAPHICS_DEFINES=/DASIO_STANDALONE /D_WEBSOCKETPP_CPP11_STL_ /D_WEBSOCKETPP_CPP11_THREAD_ /D_WIN32_WINNT=0x0601
    set GRAPHICS_INCLUDES=/Iinclude /I!OPENCV_INC! /Ithird_party\websocketpp /Ithird_party\asio\asio\include /Ithird_party\json\single_include
    cl /nologo /EHsc /std:c++17 !GRAPHICS_DEFINES! !GRAPHICS_INCLUDES! /Fo:build\ !GRAPHICS_SOURCES! /Fe:build\KungFuChessGraphics.exe /link /LIBPATH:!OPENCV_BIN! opencv_world451.lib user32.lib gdi32.lib winmm.lib ws2_32.lib wsock32.lib
    if errorlevel 1 exit /b 1
    copy /Y "!OPENCV_BIN!\opencv_world451.dll" build\ >nul
    echo Built: build\KungFuChessGraphics.exe
    call :audit_graphics_client
    if errorlevel 1 exit /b 1
    if /i "%~2"=="no-run" exit /b 0
    echo.
    build\KungFuChessGraphics.exe
    exit /b %errorlevel%

:do_console
    "%GPP%" %COMMON_FLAGS% src\main.cpp %CONSOLE_IO_SOURCES% %GAMESTATE_SOURCES% %REALTIME_SOURCES% %ENGINE_CORE_SOURCES% build\libkfc_rules.a -o build\KungFuChess.exe
    if errorlevel 1 exit /b 1
    echo Built: build\KungFuChess.exe
    echo.
    build\KungFuChess.exe
    exit /b %errorlevel%

:audit_graphics_client
where dumpbin >nul 2>&1
if errorlevel 1 (
    echo NOTE: dumpbin not on PATH — skipping GameEngine symbol audit.
    exit /b 0
)
dumpbin /SYMBOLS build\KungFuChessGraphics.exe 2>nul | findstr /i /c:"GameEngine" /c:"RealTimeArbiter" /c:"LocalEngineStateSource" /c:"Controller::" >nul
if not errorlevel 1 (
    echo ERROR: KungFuChessGraphics.exe still links forbidden engine symbols.
    exit /b 1
)
echo Verified: no GameEngine / RealTimeArbiter / Controller symbols in client binary.
exit /b 0
