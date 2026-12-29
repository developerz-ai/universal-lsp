// A value is every result its paths can produce: an `if` with no `else`, a
// bare `return`, a static local before its first write, a skipped `?.` call
// each add null; an operand no path reaches adds nothing.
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

// Ruby's nil answers calls of its own (`nil.to_s`, and any a gem adds): a
// receiver that may be nil says no one class. `&.` never sends to nil.
TEST(TypesPaths, AReceiverThatMayBeNilIsNoProofOfItsClass) {
    EXPECT_EQ(receiver_of("ruby", "x = nil\nx = build\nx.hit\n", "hit"), "");
    EXPECT_EQ(receiver_of("ruby", "class Shelf\nend\nx = nil\nx = Shelf.new\nx.hit\n", "hit"), "");
    EXPECT_EQ(receiver_of("ruby", "x = nil\nx = Far.new.freeze\nx.hit\n", "hit"), "");
    EXPECT_EQ(receiver_of("ruby", "x = nil\nx = build\nx&.hit\n", "hit"), "build");
    EXPECT_EQ(receiver_of("ruby", "class Shelf\nend\nx = nil\nx = Shelf.new\nx&.hit\n", "hit"),
              "::Shelf");
    EXPECT_EQ(receiver_of("ruby", "x = nil\nx = Far.new.freeze\nx&.hit\n", "hit"),
              receiver_of("ruby", "x = Far.new.freeze\nx.hit\n", "hit"))
        << "a path from another file";
}

TEST(TypesPaths, AConditionalWithNoElseMayGiveNil) {
    const std::string ruby = "class Shelf\nend\nclass A\n"
                             "  def f(flag)\n    if flag then Shelf.new end\n  end\n"
                             "  def g(flag)\n    Shelf.new if flag\n  end\n"
                             "  def h(k)\n    case k\n    when 1 then Shelf.new\n    end\n  end\n"
                             "  def i(flag)\n    if flag then Shelf.new else Shelf.new end\n  end\n"
                             "  def run\n    a = f(1)\n    b = g(1)\n    c = h(1)\n    d = i(1)\n"
                             "  end\nend\n";
    EXPECT_EQ(at("ruby", ruby, "a ="), "Shelf | nil");
    EXPECT_EQ(at("ruby", ruby, "b ="), "Shelf | nil") << "a modifier";
    EXPECT_EQ(at("ruby", ruby, "c ="), "Shelf | nil") << "a case with no else";
    EXPECT_EQ(at("ruby", ruby, "d ="), "Shelf");
}

TEST(TypesPaths, ANullAmongTheValuesIsKept) {
    EXPECT_EQ(at("kotlin", "class Shelf\nfun f(c: Boolean) { val x = if (c) Shelf() else null }\n",
                 "x ="),
              "Shelf?");
    EXPECT_EQ(at("ruby", "class Shelf\nend\nx = nil\nx = Shelf.new\n", "x ="), "Shelf | nil");
    EXPECT_EQ(at("ruby", "x = nil\n", "x ="), "nil");
}

TEST(TypesPaths, ABareReturnGivesNull) {
    EXPECT_EQ(at("php",
                 "<?php\nclass Repo {}\n"
                 "function make($b) { if ($b) return; return new Repo(); }\n$x = make(1);\n",
                 "$x ="),
              "Repo | null");
    EXPECT_EQ(at("ruby",
                 "class Repo\nend\nclass A\n  def make(b)\n    return if b\n    Repo.new\n  end\n"
                 "  def run = (x = make(1))\nend\n",
                 "x ="),
              "Repo | nil");
    EXPECT_EQ(at("python",
                 "class Repo: pass\ndef make(b):\n    if b:\n        return\n    return Repo()\n"
                 "x = make(1)\n",
                 "x ="),
              "Repo")
        << "None has no members: whatever is read of the result is a Repo's";
    EXPECT_EQ(at("typescript",
                 "class Repo {}\nfunction make(b: boolean) { if (b) return; return new Repo(); }\n"
                 "const x = make(true);\n",
                 "x ="),
              "Repo | undefined")
        << "as the compiler says it: no longer Repo alone";
}

TEST(TypesPaths, AFunctionThatRunsOffItsEndGivesNull) {
    EXPECT_EQ(at("php",
                 "<?php\nclass Repo {}\n"
                 "function make($b) { if ($b) { return new Repo(); } }\n$x = make(1);\n",
                 "$x ="),
              "Repo | null");
}

TEST(TypesPaths, AStaticLocalIsNullBeforeItsFirstWrite) {
    const std::string php = "<?php\nclass Shelf {}\n"
                            "function shelf($ready) { static $x; if ($ready) { $x = new Shelf(); }"
                            " return $x; }\n$y = shelf(false);\n"
                            "function kept() { static $k = 1; return $k; }\n$z = kept();\n";
    EXPECT_EQ(at("php", php, "$y ="), "Shelf | null");
    EXPECT_EQ(at("php", php, "$z ="), "int") << "its initial value is a write";
}

TEST(TypesPaths, ASkippedCallGivesNull) {
    const std::string csharp =
        "class Store { public Store Next() => this; public int Count() => 1; }\n"
        "class A { void F(Store given) {\n"
        "  var x = given.Next()?.Next(); var y = given?.Count();\n"
        "  var z = given.Next()!.Next(); } }\n";
    EXPECT_EQ(at("csharp", csharp, "x ="), "Store?");
    EXPECT_EQ(at("csharp", csharp, "y ="), "int?") << "a value type";
    EXPECT_EQ(at("csharp", csharp, "z ="), "Store");
    EXPECT_EQ(
        at("kotlin",
           "class Shelf { fun next(): Shelf = this }\nfun f(s: Shelf) { val x = s?.next() }\n",
           "x ="),
        "Shelf?");
    EXPECT_EQ(at("typescript",
                 "class Shelf { next(): Shelf { return this; } }\n"
                 "function f(s: Shelf) { const x = s?.next(); }\n",
                 "x ="),
              "Shelf")
        << "TypeScript types it by the object: one never undefined is never skipped";
    // Ruby's `&.` gives nil where the receiver is nil, whatever the call gives.
    const std::string shelf = "class Shelf\n  def label\n    \"s\"\n  end\nend\n";
    EXPECT_EQ(at("ruby", shelf + "x = nil\nx = Shelf.new\ny = x&.label\n", "y ="), "String | nil");
    EXPECT_EQ(at("ruby", shelf + "x = Shelf.new\ny = x&.label\n", "y ="), "String")
        << "never nil: never skipped";
}

TEST(TypesPaths, AnOptionalPropertyMayBeUndefined) {
    for (const std::string_view language : {"typescript", "tsx"}) {
        const std::string text = "class Store {}\n"
                                 "interface Panel { title?: string; size: number }\n"
                                 "class Box { held?: Store; kept: Store = new Store(); }\n"
                                 "function f(p: Panel, b: Box) {\n"
                                 "  const t = p.title; const s = p.size;\n"
                                 "  const h = b.held; const k = b.kept; }\n";
        EXPECT_EQ(at(language, text, "t ="), "string | undefined") << language;
        EXPECT_EQ(at(language, text, "s ="), "number") << language;
        EXPECT_EQ(at(language, text, "h ="), "Store | undefined") << language;
        EXPECT_EQ(at(language, text, "k ="), "Store") << language;
    }
}

TEST(TypesPaths, AnOperandNoPathReachesIsNoResult) {
    const auto held = [](const std::string& left) {
        return at("ruby",
                  "class Store\nend\ndef f(store)\n  held = " + left + " && Store.new\nend\n",
                  "held =");
    };
    EXPECT_EQ(held("nil"), "nil") << "`Store.new` never runs";
    EXPECT_EQ(held("Store.new"), "Store");
    EXPECT_EQ(
        at("kotlin", "class Shelf\nclass Cache\nfun f(s: Shelf) { val x = s ?: Cache() }\n", "x ="),
        "Shelf")
        << "the right of an elvis runs only on null";
}

} // namespace
