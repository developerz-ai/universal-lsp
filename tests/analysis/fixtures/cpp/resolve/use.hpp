// Fixture for case 1: header using statements through >1 include level.
// use.hpp: declares namespace a with function f, and re-exports via using directive
namespace a {
int f();
}

// Propagates the using directive to any TU that includes it
using namespace a;