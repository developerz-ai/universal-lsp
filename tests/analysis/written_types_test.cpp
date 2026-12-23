// C and C++: a type written out where variables or fields of it are declared.
#include "analysis/extract/file_facts.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::analysis::test::extract;

// `struct S { int x; } s;` declares `S` beside `s`, not in it. What a type without a name
// holds has no other holder than the variable.
TEST(WrittenTypes, OneIsHeldByWhatHoldsTheDeclaration) {
    const auto names = [](const char* language, const std::string& source) {
        const auto f = extract(language, source);
        std::string out;
        for (const auto name : f.defs.qualified_name) {
            out += (out.empty() ? "" : " ") + std::string(f.str(name));
        }
        return out;
    };
    for (const auto& [source, want] : std::vector<std::pair<std::string, std::string>>{
             {"struct S { int x; } s;", "s S S.x"},
             {"struct S { int x; } s, *p, a[2];", "s p a S S.x"},
             {"union U { int i; } u;", "u U U.i"},
             {"enum E { A } e;", "e E E.A"},
             {"struct S { int x; } MARK;", "MARK S S.x"},
             {"static const struct S { int x; } t[] = {{1}};", "t S S.x"},
             {"struct O { struct I { int y; } in, *q; enum K { B } k; };",
              "O O.in O.q O.I O.I.y O.k O.K O.K.B"},
             {"struct S { int x; } f(void) { struct S s = {1}; return s; }", "f S S.x"},
             {"struct { int x; } s;", "s s.x"},
             {"struct { struct I { int y; } in; } s;", "s s.in s.I s.I.y"},
             {"typedef struct S { int x; } S_t;", "S_t S S.x"}}) {
        EXPECT_EQ(names("c", source), want) << source;
        if (source.find("(void)") == std::string::npos) { // C++ defines no type there
            EXPECT_EQ(names("cpp", source), std::regex_replace(want, std::regex("\\."), "::"))
                << source;
        }
    }
    EXPECT_EQ(names("cpp", "class T { void f(); } t;"), "t T T::f");
    EXPECT_EQ(names("cpp", "enum class E { A } e = E::A;"), "e E E::A");
    EXPECT_EQ(names("cpp", "namespace n { struct S { int x; } s; }"), "n n::s n::S n::S::x");
    EXPECT_EQ(names("cpp", "class O { struct I { int y; } in; };"), "O O::in O::I O::I::y");
}

} // namespace
