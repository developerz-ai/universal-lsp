// Fixture for case 7: block-scope reach inside lambdas and nested classes.
// Tests that enclosing function using statement applies to lambda body by position,
// and nested class scoping rules.

#include "outer_ns.hpp"

void test_lambdas() {
    using namespace outer;

    // Lambda that captures nothing and uses outer::f
    auto lambda1 = []() { return f(); };

    // Nested class inside lambda
    struct NestedInsideLambda {
        void method() { return f(); }
    };

    // Lambda with nested class
    auto lambda2 = []() {
        struct NestedInLambda {
            int f();
        };
    };
}