// What a name, a constructor or a missing value must not be taken for: each
// test is a program whose certain answer was once the wrong one, in every
// language the shape exists in.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::string at(std::string_view language, const std::string& text, std::string_view needle) {
    return test::type_at(test::infer_text(language, text), text, needle);
}

// ---- null ------------------------------------------------------------------

TEST(TypesNull, AHoverSaysWhatMayBeNull) {
    const std::string php = "<?php\nclass Shelf { public ?Shelf $next = null;\n"
                            "  function find(): ?Shelf { return null; }\n"
                            "  function f(Shelf $s) { $x = $this->find(); $y = $x ?? $s;\n"
                            "    $z = $x ?: $s; $w = $x->find(); $v = $this->next; } }\n";
    EXPECT_EQ(at("php", php, "find(): ?"), "() -> Shelf | null");
    EXPECT_EQ(at("php", php, "$x ="), "Shelf | null");
    EXPECT_EQ(at("php", php, "$y ="), "Shelf") << "`??` gives the left side when it is not null";
    EXPECT_EQ(at("php", php, "$z ="), "Shelf");
    EXPECT_EQ(at("php", php, "$w ="), "Shelf | null") << "a call looks through it";
    EXPECT_EQ(at("php", php, "$v ="), "Shelf | null");
    const std::string kotlin = "class Shelf { fun find(): Shelf? = null\n"
                               "  fun f(s: Shelf) { val x = this.find()\n val y = x ?: s\n"
                               "    val z = x!!\n val w = s as? Shelf } }\n";
    EXPECT_EQ(at("kotlin", kotlin, "find(): S"), "() -> Shelf?");
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "Shelf?");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "Shelf");
    EXPECT_EQ(at("kotlin", kotlin, "z ="), "Shelf");
    EXPECT_EQ(at("kotlin", kotlin, "w ="), "Shelf?");
    const std::string csharp = "class Shelf { Shelf? Find() => null; void F(Shelf s, object o) {\n"
                               "  var x = this.Find(); var y = x ?? s; var z = x!;\n"
                               "  var w = o as Shelf; int? n = 1; } }\n";
    EXPECT_EQ(at("csharp", csharp, "Find() =>"), "() => Shelf?");
    EXPECT_EQ(at("csharp", csharp, "x ="), "Shelf?");
    EXPECT_EQ(at("csharp", csharp, "y ="), "Shelf");
    EXPECT_EQ(at("csharp", csharp, "z ="), "Shelf");
    EXPECT_EQ(at("csharp", csharp, "w ="), "Shelf?");
    EXPECT_EQ(at("csharp", csharp, "n ="), "int?");
    const std::string ts = "class Shelf { find(): Shelf | undefined { return undefined; } }\n"
                           "const a = new Shelf().find();\nconst b = a!;\n";
    EXPECT_EQ(at("typescript", ts, "a ="), "Shelf | undefined");
    EXPECT_EQ(at("typescript", ts, "b ="), "Shelf");
}

TEST(TypesNull, WhatMayBeFalseIsPartOfAnAnd) {
    const auto held = [](const std::string& left) {
        return at("ruby",
                  "class Store\n  def ok = true\n  def again = self\nend\nclass A\n"
                  "  def f(key)\n    store = Store.new\n    held = " +
                      left + " && Store.new\n  end\nend\n",
                  "held =");
    };
    EXPECT_EQ(held("key"), "<none>") << "`false`, for all this file knows";
    EXPECT_EQ(held("true"), "<none>") << "a boolean";
    EXPECT_EQ(held("store.ok"), "<none>");
    EXPECT_EQ(held("store"), "Store") << "never false, so never the result";
    EXPECT_EQ(held("store.again"), "Store");
    EXPECT_EQ(held("nil"), "Store") << "nil aside, as everywhere";
}

} // namespace
