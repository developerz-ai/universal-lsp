// What a parameter is inside its function, in every language that has the
// shape: a vararg is an array of what it is spelled as, a default is the
// value after `=` whatever comment stands between, a lambda's bare parameter
// is declared once.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::string at(std::string_view language, const std::string& text, std::string_view needle) {
    return test::type_at(test::infer_text(language, text), text, needle);
}

/// The type the receiver of the call `called` has in the extracted facts.
std::string receiver_of(std::string_view language, const std::string& text,
                        std::string_view called) {
    const auto f = test::extract(language, text);
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.str(f.refs.name[r]) == called && f.refs.receiver[r].length != 0) {
            return std::string(f.str(f.refs.receiver_type[r]));
        }
    }
    return "<no such call>";
}

TEST(TypesParameters, AVarargIsAnArray) {
    const std::string kotlin =
        "class Shape\n"
        "fun f(vararg extra: Shape, n: Int) { val x = extra\n extra.hit() }\n"
        "fun g(vararg n: Int) { val y = n\n n.hit() }\n";
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "Array<Shape>");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "<none>") << "an IntArray: no class this file reads";
    EXPECT_EQ(receiver_of("kotlin", kotlin, "hit"), "Array<Shape>");
    const std::string java = "class Shape { void f(Shape... xs) { var y = xs; xs.hit(); } }\n";
    EXPECT_NE(at("java", java, "y ="), "Shape");
    EXPECT_NE(receiver_of("java", java, "hit"), "Shape");
    const std::string go =
        "package p\ntype Shape struct{}\nfunc f(xs ...Shape) { y := xs\n xs.Hit() }\n";
    EXPECT_NE(at("go", go, "y :="), "Shape");
    EXPECT_NE(receiver_of("go", go, "Hit"), "Shape");
    const std::string php =
        "<?php\nclass Shape {}\nfunction f(Shape ...$xs) { $y = $xs; $xs->hit(); }\n";
    EXPECT_NE(at("php", php, "$y ="), "Shape");
    EXPECT_NE(receiver_of("php", php, "hit"), "Shape");
    const std::string python = "class Shape: pass\ndef f(*xs: Shape):\n    y = xs\n    xs.hit()\n";
    EXPECT_NE(at("python", python, "y ="), "Shape");
    EXPECT_NE(receiver_of("python", python, "hit"), "Shape");
}

TEST(TypesParameters, ADefaultIsTheValueAfterItsComment) {
    const std::string kotlin = "fun f(x: Int = /* note */ 1) = x\n";
    EXPECT_EQ(at("kotlin", kotlin, "f(x"), "(Int) -> Int");
    const std::string header = "class Store\nclass A(p: Store) { val x = /* note */ p }\n";
    EXPECT_EQ(at("kotlin", header, "x ="), "Store") << "an initializer sees the header";
}

// PHP `Repo $r = null`: a call that leaves it out gives it null.
TEST(TypesParameters, ANullDefaultMayBeWhatItHolds) {
    const std::string php = "<?php\nclass Repo {}\n"
                            "function f(Repo $r = null, bool $b = false, ?Repo $q = null) {\n"
                            "  $x = $r; $y = $b; $z = $q; }\n";
    EXPECT_EQ(at("php", php, "$x ="), "Repo | null");
    EXPECT_EQ(at("php", php, "$y ="), "bool") << "false is a bool's own";
    EXPECT_EQ(at("php", php, "$z ="), "Repo | null");
}

TEST(TypesParameters, ALambdasBareParameterIsDeclaredOnce) {
    // Counted twice, `f` took two arguments and the call below was one short.
    const std::string csharp = "class A { void F() { var f = x => x; f(1); } }\n";
    const auto in = test::infer_text("csharp", csharp);
    EXPECT_TRUE(in.types->diagnostics().empty());
    EXPECT_EQ(test::type_at(in, csharp, "f ="), "(unknown) => unknown");
}

} // namespace
