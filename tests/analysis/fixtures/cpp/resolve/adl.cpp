// Fixture for case 5: argument-dependent lookup.
// Tests f(x) where x is ns::T and ns::f exists: no ADL, name-only guess stays as candidate.

#include "arg_directive.hpp"

void call_f() {
    arg::T t;
    f(t); // name-only candidate, no ADL resolution
}