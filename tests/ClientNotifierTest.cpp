#include "doctest.h"
#include "WebSocketServerTestPeer.h"
#include "server/ClientNotifier.h"

#include <memory>
#include <string>
#include <vector>

namespace {

class PayloadTransport : public IClientTransport {
public:
    std::vector<std::string> sent;
    bool succeed = true;

    bool send(ConnectionHdl /*hdl*/, const std::string& payload) override {
        sent.push_back(payload);
        return succeed;
    }
};

struct NotifierFixture {
    ConnectionRegistry registry;
    PayloadTransport transport;
    ClientNotifier notifier{registry, transport};
    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    ConnectionHdl a = makeTestHdl(aliveA);
    ConnectionHdl b = makeTestHdl(aliveB);

    NotifierFixture() {
        registry.registerConnection(a);
        registry.setAuthenticated(a, "alice", 1200, 1);
        registry.registerConnection(b);
        registry.setAuthenticated(b, "bob", 1200, 2);
    }
};

}  // namespace

TEST_CASE("ClientNotifier sends to a handle even before AUTH") {
    NotifierFixture f;
    std::shared_ptr<void> alive;
    f.notifier.send(makeTestHdl(alive), "hello");
    CHECK(f.transport.sent == std::vector<std::string>{"hello"});
}

TEST_CASE("ClientNotifier skips users it cannot reach") {
    NotifierFixture f;
    f.notifier.sendToUser(0, "none");
    f.notifier.sendToUser(-1, "none");
    f.notifier.sendToUser(99, "none");
    f.registry.removeConnection(f.a);
    f.notifier.sendToUser(1, "gone");
    CHECK(f.transport.sent.empty());
}

TEST_CASE("ClientNotifier sendAll keeps the order and skips unknown users") {
    NotifierFixture f;
    f.notifier.sendAll({{2, "first"}, {99, "skipped"}, {1, "second"}});
    CHECK(f.transport.sent == std::vector<std::string>{"first", "second"});

    f.notifier.sendAll({});
    CHECK(f.transport.sent.size() == 2);
}

TEST_CASE("ClientNotifier goes on after a failed send") {
    NotifierFixture f;
    f.transport.succeed = false;
    f.notifier.sendAll({{1, "x"}, {2, "y"}});
    CHECK(f.transport.sent.size() == 2);
}
