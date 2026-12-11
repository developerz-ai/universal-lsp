// Fixture for case 4: inline namespaces.
// Tests namespace a { inline namespace v1 { int f(); } } then a::f() finding
// a::v1::f as a::f.

#include "inline_ns.hpp"

void test_inline() {
    // main.cpp: reaching a::f() should find a::v1::f as a::f
    // Inline namespace v1 is merged into a, so a::f resolves to a::v1::f
    int x = a::f();
    (void)x;
}