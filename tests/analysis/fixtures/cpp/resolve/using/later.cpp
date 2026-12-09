#include "ping.hpp"

// The operand is looked up where the directive is written: later::gamma is
// declared after it, so `gamma` is the global ::gamma.
namespace later {
using namespace gamma;

namespace gamma {
int tick();
} // namespace gamma

int tenth() {
    return tick();
}
} // namespace later

// `::alpha` is the global alpha, whatever encloses the directive.
namespace other {
int eleventh() {
    using namespace ::alpha;
    return pong();
}
} // namespace other
