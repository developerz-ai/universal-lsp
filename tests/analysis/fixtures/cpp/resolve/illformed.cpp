// Fixture for case 8: using namespace inside class body is ill-formed C++.
// Tests that broken code does not produce a false certain edge;
// ambiguous targets remain candidates.

#include "illformed_base.hpp"
#include "illformed_class.hpp"

// other.hpp: defines another namespace with Store to create ambiguity
namespace app {
struct Store {};
} // namespace app

// main.cpp: including the ill-formed header should not create
// a certain edge for using namespace inside class body
#include "illformed_class.hpp"

void test_illformed() {
    // Even though using namespace lib in class body is ill-formed,
    // the resolver should not produce a certain edge - only candidates.
    lib::Store s;
    (void)s;
}