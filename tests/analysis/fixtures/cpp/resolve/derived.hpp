// Fixture for case 6: class member using declarations (using Base::f;) and using-enum (using enum
// E;). derived.hpp: derives from Base and uses using-declaration and using-enum
namespace derived {

// using-declaration of member function
using base::Base::f;
// using-enum
using enum base::E;

struct Derived : base::Base {
    int g();
};

} // namespace derived