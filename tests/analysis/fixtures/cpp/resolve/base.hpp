// Fixture for case 6: class member using declarations (using Base::f;) and using-enum (using enum
// E;). base.hpp: defines base class with member function f and enum E
namespace base {

enum class E { Val1, Val2 };

struct Base {
    int f();
    int val;
};

} // namespace base