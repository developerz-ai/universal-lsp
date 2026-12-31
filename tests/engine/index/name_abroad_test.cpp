// C code used from another language (plugins' `receivers.foreign_names`): no edge crosses, and
// each place there that may mean it is told, or "nothing uses it" would be a guess.
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Places = std::set<std::string>;

class NameAbroad : public NameUses {
protected:
    Places quoted(const std::string& spec) const {
        Places out;
        for (const auto& use : scan(spec).quoted) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }
};

const std::string kFast = "int fast_two(int n) { return n * 2; }\n"
                          "static int own(int n) { return n; }\n"
                          "int fast_four(int n) { return fast_two(own(n)); }\n"
                          "enum mode { FAST_ON, FAST_OFF };\n"
                          "#define FAST_MAX 4\n"
                          "struct fast_box { int width; };\n"
                          "int main(void) { return 0; }\n";

TEST_F(NameAbroad, EveryLanguageThatCanLinkItIsLookedIn) {
    load({{"src/fast.c", kFast},
          {"a.swift", "import CFast\nfunc go() -> Int32 { return fast_four(3) }\n"},
          {"b.py", "import ctypes\nlib = ctypes.CDLL(\"x\")\nprint(lib.fast_four(2))\n"},
          {"c.lua", "local ffi = require('ffi')\nffi.cdef[[int fast_four(int);]]\n"
                    "print(ffi.C.fast_four(2))\n"},
          {"d.ts", "import { dlopen } from \"bun:ffi\";\n"
                   "const lib = dlopen(\"x\", { fast_four: { returns: \"i32\" } });\n"
                   "lib.symbols.fast_four(2);\n"},
          {"e.go", "package e\n\nimport \"C\"\n\nfunc E() { C.fast_four(2) }\n"}});
    EXPECT_EQ(unexplained("src/fast.c:fast_four"),
              (Places{"a.swift:2", "b.py:3", "c.lua:2", "c.lua:3", "d.ts:2", "d.ts:3", "e.go:5"}));
    EXPECT_TRUE(scan("src/fast.c:fast_four").languages.empty()); // all there are
}

TEST_F(NameAbroad, WhatNoOtherFileCanNameIsNotLookedFor) {
    load({{"src/fast.c", kFast}, {"a.swift", "func go(b: Box) { own(1); main(); b.width = 2 }\n"}});
    EXPECT_EQ(unexplained("own"), Places{});
    EXPECT_EQ(unexplained("main"), Places{});
    EXPECT_EQ(unexplained("fast_box.width"), Places{});
    EXPECT_EQ(scan("own").languages, (std::vector<std::string>{"c"}));
}

TEST_F(NameAbroad, ConstantsMacrosAndTypesAreSeenToo) {
    load({{"src/fast.c", kFast},
          {"a.swift", "func go(b: fast_box) -> Bool {\n  return FAST_MAX == 4\n"
                      "    && mode() == FAST_ON\n}\n"}});
    EXPECT_EQ(unexplained("fast_box"), Places{"a.swift:1"});
    EXPECT_EQ(unexplained("FAST_MAX"), Places{"a.swift:2"});
    EXPECT_EQ(unexplained("FAST_ON"), Places{"a.swift:3"});
    EXPECT_EQ(unexplained("FAST_OFF"), Places{});
}

TEST_F(NameAbroad, AHeaderHandsOutWhatIsStaticInIt) {
    load({{"include/fast.h", "static inline int fast_get(void) { return 1; }\n"},
          {"a.swift", "import CFast\nlet one = fast_get()\n"}});
    EXPECT_EQ(unexplained("fast_get"), Places{"a.swift:2"});
}

TEST_F(NameAbroad, ANameOfItsOwnThereIsNoUse) {
    load({{"src/fast.c", kFast},
          {"a.py", "def fast_four(n):\n    return n + 1\n\n\nprint(fast_four(1))\n"},
          {"b.py", "def go(fast_four):\n    return fast_four\n"},
          {"c.ts",
           "// fast_four is quick\nfunction go() { const fast_four = 1; return fast_four; }\n"
           "console.log(\"the fast_four of it\");\n"}});
    EXPECT_EQ(unexplained("fast_four"), Places{});
    EXPECT_EQ(quoted("fast_four"), Places{});
}

// `dlsym`, `getattr`: told as a string that has the name, as in the symbol's own language.
TEST_F(NameAbroad, AStringThatIsTheNameIsToldAsOne) {
    load({{"src/fast.c", kFast},
          {"a.py", "import ctypes\nrun = getattr(ctypes.CDLL(\"x\"), \"fast_four\")\n"}});
    EXPECT_EQ(unexplained("fast_four"), Places{});
    EXPECT_EQ(quoted("fast_four"), Places{"a.py:2"});
}

// What only declares it there stands for it: that is the use, and so is what a certain edge
// says of who calls the declaration.
TEST_F(NameAbroad, ADeclarationThereStandsForIt) {
    load({{"src/fast.c", kFast},
          {"Native.cs", "using System.Runtime.InteropServices;\nclass Native {\n"
                        "  [DllImport(\"fast\")]\n  internal static extern int fast_four(int n);\n"
                        "  int Go() { return fast_four(1); }\n}\n"},
          {"n.zig", "extern fn fast_four(n: c_int) c_int;\n"
                    "pub fn go() c_int { return fast_four(1); }\n"},
          {"n.rs", "extern \"C\" {\n    fn fast_four(\n        n: i32,\n    ) -> i32;\n}\n"
                   "pub fn go() -> i32 { unsafe { fast_four(1) } }\n"},
          {"n.d.ts", "declare function fast_four(n: number): number;\n"}});
    EXPECT_EQ(unexplained("src/fast.c:fast_four"),
              (Places{"Native.cs:4", "Native.cs:5", "n.zig:1", "n.zig:2", "n.rs:2", "n.rs:6",
                      "n.d.ts:1"}));
}

// The index has not seen the save: what it says of the declaration then explains nothing.
TEST_F(NameAbroad, ADeclarationSavedSinceItWasIndexedStandsForItStill) {
    const std::string native = "using System.Runtime.InteropServices;\nclass Native {\n"
                               "  [DllImport(\"fast\")]\n"
                               "  internal static extern int fast_four(int n);\n}\n";
    load({{"src/fast.c", kFast},
          {"Native.cs", native},
          {"Use.cs", "class Use {\n  int Go() { return Native.fast_four(1); }\n}\n"}});
    ASSERT_EQ(unexplained("src/fast.c:fast_four"), (Places{"Native.cs:4", "Use.cs:2"}));
    spit(repo() / "Native.cs", "// Saved.\n" + native);
    EXPECT_EQ(unexplained("src/fast.c:fast_four"), (Places{"Native.cs:5", "Use.cs:2"}));
}

// C++ gives a name the linker's way in `extern "C"` alone.
TEST_F(NameAbroad, OnlyWhatCppLinksAsCIsSeen) {
    load({{"src/fast.cpp", "namespace fast {\nint mangled(int n) { return n; }\n"
                           "extern \"C\" int plain(int n) { return mangled(n); }\n}\n"},
          {"src/more.hpp", "extern \"C\" {\nint later(int n);\n}\nclass More {};\n"},
          {"src/more.cpp", "#include \"more.hpp\"\nint later(int n) { return n; }\n"},
          {"a.swift", "func go() { mangled(1); plain(1); later(1); More() }\n"}});
    EXPECT_EQ(unexplained("mangled"), Places{});
    EXPECT_EQ(unexplained("More"), Places{});
    EXPECT_EQ(unexplained("plain"), Places{"a.swift:1"});
    EXPECT_EQ(unexplained("src/more.cpp:later"), Places{"a.swift:1"});
}

// What is over the size limit is in no index, and may use it all the same.
TEST_F(NameAbroad, AFileThatIsTooLargeIsNamed) {
    std::string large = "import CFast\nfunc go() -> Int32 { return fast_four(3) }\n";
    while (large.size() <= std::size_t{4} << 20) {
        large += "// a line of it that nothing asks for\n";
    }
    load({{"src/fast.c", kFast}, {"a.swift", large}});
    const auto uses = scan("fast_four");
    ASSERT_EQ(uses.passed_over.size(), 1U);
    EXPECT_EQ(uses.passed_over.front().path, "a.swift");
    EXPECT_TRUE(scan("own").passed_over.empty()) << "no other file can name it";
}

// The files of both are counted: what the first pass left is not forgotten by the second.
TEST_F(NameAbroad, FilesLeftInEitherPassAreCounted) {
    load({{"src/fast.c", kFast},
          {"src/use.c", "#define GO(x) fast_four(x)\nint x = 1; /* fast_four */\n"},
          {"a.swift", "func go() { fast_four(3) }\n"}});
    const indexer::NameScan scan{.root = repo(), .limit = 50, .most_parsed = 0};
    const auto uses = indexer::unexplained_uses(*snap_, node("fast_four"), scan);
    EXPECT_FALSE(uses.complete);
    EXPECT_TRUE(uses.left);
    EXPECT_GE(uses.unread, 1U);
}

} // namespace
} // namespace ulsp::test
