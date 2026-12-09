#include "ping.hpp"

// `alpha` inside outer is outer::alpha before the global ::alpha.
namespace outer {
using namespace alpha;
} // namespace outer

// A namespace-scope directive belongs to the namespace: it still applies
// when the namespace is reopened later in the file.
namespace outer {
int seventh() {
    return pong();
}
} // namespace outer
