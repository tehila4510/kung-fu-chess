#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#ifdef _WIN32
#include <stdlib.h>
#else
#include <cstdlib>
#endif

int main(int argc, char** argv) {
    // WebSocketServer requires SESSION_TICKET_SECRET; unit tests share this main.
#ifdef _WIN32
    _putenv_s("SESSION_TICKET_SECRET", "test-session-ticket-secret");
#else
    setenv("SESSION_TICKET_SECRET", "test-session-ticket-secret", 1);
#endif
    doctest::Context context;
    context.applyCommandLine(argc, argv);
    return context.run();
}
