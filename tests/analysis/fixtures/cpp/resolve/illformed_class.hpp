// Fixture for case 8: using namespace inside class body is ill-formed C++.
// illformed_class.hpp: class body with ill-formed using directive
// (using namespace lib; inside class body is ill-formed in C++)
class MyClass {
public:
    // using namespace lib;  // ill-formed in C++ - should not produce certain edge
    // The resolver should not produce a false certain edge for this;
    // ambiguous targets (like other.hpp:app::Store) remain candidates only.
};