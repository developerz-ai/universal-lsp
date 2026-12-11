// Fixture for case 6: using-declarations of members (using Base::f;) and using-enum (using enum
// E;). Tests class member using and using-enum semantics.

#include "base.hpp"
#include "derived.hpp"

void test_class_using() {
    // using Base::f and using enum base::E should be visible
    // in Derived scope, and using enum should bring Val1, Val2 into scope

    derived::Derived d;
    int x = d.f(); // should resolve via using-declaration
    (void)x;

    // Using enum brings Val1, Val2 into derived scope
    derived::E e = derived::E::Val1;
    (void)e;
}