#include "relay.hpp"

// A preprocessor conditional is not a block: the directive reaches the call.
int twelfth() {
#if 1
    using namespace net::a;
#endif
    return ping();
}

// `relay` holds `using namespace net::a;`: directives are transitive.
int fourteenth() {
    using namespace relay;
    return ping();
}

// The operand's spelling is its segments, whatever the spacing.
int fifteenth() {
    // clang-format off
    using namespace net :: b;
    // clang-format on
    return ping();
}

// Only the overloads declared before `using ov::g;` are introduced.
namespace ov {
inline void g(double) {}
} // namespace ov

using ov::g;

namespace ov {
inline void g(int) {}
} // namespace ov

void sixteenth() {
    g(0);
}
