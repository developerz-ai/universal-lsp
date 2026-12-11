// Fixture for case 3: namespace aliases.
// Tests namespace fs = std::filesystem; using namespace fs; and fs::f() resolution
// through the alias.

#include "filesystem.hpp"

// main.cpp: uses namespace alias and resolves through it
namespace fs = std::filesystem; // alias declaration
using namespace fs;             // using directive through alias

void test_aliases() {
    // fs::f() should resolve through the namespace alias fs = std::filesystem
    // and find fs::f() from filesystem.hpp
    int x = fs::f();
    (void)x;
}