// Fixture for case 1: header using statements through >1 include level.
// main.cpp reaching wrapper.hpp can see f via the transitive using directive.
#include "wrapper.hpp"

void test_indirect() {
    // f should be visible through the transitive using directive from ancestor headers
    int result = f();
    (void)result;
}