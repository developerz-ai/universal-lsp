// Fixture for case 2: transitive directives not include-aware.
// Tests that using namespace b; does not pick up b's directives from files
// the TU never includes, only from included headers.

// test_a.hpp: defines namespace a with function f
namespace a {
int f();
}

// test_b.hpp: defines namespace b with function g
namespace b {
int g();
}

// main.cpp includes test_a.hpp only - should NOT see b::g
// because test_b.hpp is never included, only test_a.hpp is.
#include "test_a.hpp"

// using namespace b; should NOT bring in b's directives because
// test_b.hpp is not included by this TU
using namespace b;

void test_outside() {
    // Only a::f should be reachable (via transitive include),
    // but b::g is NOT reachable because test_b.hpp is not included.
    int x = f(); // should resolve to a::f
    (void)x;
}