#include "ping.hpp"

// A block-local using-directive reaches its own block only.
int first() {
    using namespace net::a;
    return ping();
}

int second() {
    using namespace net::b;
    return ping();
}

int third() {
    return ping();
}

// ...and only after it is written.
int fourth() {
    const int x = ping();
    using namespace net::a;
    return x + ping();
}

// A directive in an inner block ends with that block.
int eighth() {
    { using namespace net::a; }
    using namespace net::b;
    return ping();
}

// An operand is looked up from where it is written: `a` inside net is net::a.
namespace net {
int sixth() {
    using namespace a;
    return ping();
}

int ninth() {
    using b::ping;
    return ping();
}
} // namespace net

// A bare namespace operand is a directive too, never an #include.
using namespace alpha;

int fifth() {
    return pong();
}
