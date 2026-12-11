#ifndef ULSP_TESTS_ANALYSIS_FIXTURES_CPP_RESOLVE_INDIRECT_USING_HPP
#define ULSP_TESTS_ANALYSIS_FIXTURES_CPP_RESOLVE_INDIRECT_USING_HPP

// Fixture for case 1: header using statements through >1 include level.
// Defines use.hpp with using a::f; and wrap.hpp including use.hpp,
// testing that main.cpp reaching wrap.hpp can see f via the using directive.

// use.hpp: declares namespace a with function f, and re-exports via using directive
namespace a {
int f();
}

// Propagates the using directive to any TU that includes it
using namespace a;

// wrap.hpp: includes use.hpp transitively
#include "use.hpp"

// main.cpp: reaches wrap.hpp and can see f via the transitive using directive
// #include "wrap.hpp"  (omitted from this header-only fixture; included via main.cpp's includes)

// The test expects that f is visible through the transitive using directive
// from ancestor headers.

#endif // ULSP_TESTS_ANALYSIS_FIXTURES_CPP_RESOLVE_INDIRECT_USING_HPP