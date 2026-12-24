// A header can be read more than once in one translation unit, under an `#if`
// one time and not another, and can change between two settles: which reading
// a name means is decided where the name is used.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using test::Files;
using test::targets;
using test::Targets;

// decl.hpp's `using` is read again through wrap.hpp, after the second `f`.
TEST(CppVisits, AHeaderInARepeatedHeaderIsReadAgain) {
    const Files files{{"decl.hpp", "using a::f;\n"},
                      {"wrap.hpp", "#include \"decl.hpp\"\n"},
                      {"main.cpp", "namespace a {\nvoid f() {}\n}\n#include \"wrap.hpp\"\n"
                                   "namespace a {\nvoid f(int) {}\n}\n#include \"wrap.hpp\"\n"
                                   "void run() { f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"main.cpp:6"});
}

TEST(CppVisits, AnIncludeUnderAnIfIsADoubtUntilTheNextOne) {
    for (const std::string guard : {"#pragma once\n", "// read each time\n"}) {
        SCOPED_TRACE(guard);
        const std::string branch = "#if A\n#include \"f.hpp\"\n#endif\n";
        const std::string plain = "#include \"f.hpp\"\n";
        const std::string run = "void run() { f(); }\n";
        const auto at = [&](const std::string& main) {
            return targets(Files{{"f.hpp", guard + "void f();\n"}, {"main.cpp", main}});
        };
        EXPECT_EQ(at(branch + run + plain), Targets{"? f.hpp:2"});
        EXPECT_EQ(at(branch + plain + run), Targets{"f.hpp:2"});
        EXPECT_EQ(at(plain + run + branch), Targets{"f.hpp:2"});
    }
}

// The same for a directive a header holds, at each place that uses it.
TEST(CppVisits, ADirectiveIsAsSureAsItsIncludeWas) {
    const std::string lib = "namespace lib {\nvoid f();\n}\n";
    const std::string branch = "#if A\n#include \"use.hpp\"\n#endif\n";
    const std::string plain = "#include \"use.hpp\"\n";
    const std::string run = "void run() { f(); }\n";
    const auto at = [&](const std::string& main) {
        return targets(
            Files{{"use.hpp", "#pragma once\nusing namespace lib;\n"}, {"main.cpp", lib + main}});
    };
    EXPECT_EQ(at(branch + run + plain), Targets{"? main.cpp:2"});
    EXPECT_EQ(at(branch + plain + run), Targets{"main.cpp:2"});
}

// Read again after `b::a` is there, `a` is that one: both statements hold.
TEST(CppVisits, AStatementReadAgainMayNameAnotherNamespace) {
    const std::string first = "namespace a {\nvoid f();\n}\n";
    const std::string second = "namespace b { namespace a {\nvoid f(int);\n} }\n";
    const std::string include = "#include \"use.hpp\"\n";
    const std::string calls = "namespace b { void run() { f(); f(1); } }\n";
    const auto with = [&](const std::string& statement) {
        return targets(Files{{"use.hpp", "namespace b { " + statement + " }\n"},
                             {"main.cpp", first + include + second + include + calls}},
                       "main.cpp:b::run");
    };
    EXPECT_EQ(with("using a::f;"), (Targets{"main.cpp:2", "main.cpp:6"}));
    // What `b::a` holds shows in `b` itself, and hides what `::a` shows outside.
    EXPECT_EQ(with("using namespace a;"), (Targets{"? main.cpp:6", "main.cpp:6"}));
}

// The wrapper is read once: if not under the `#if`, then after it.
TEST(CppVisits, WhatAHeaderReadLaterIncludesIsReadToo) {
    const auto at = [](const std::string& main) {
        return targets(Files{{"child.hpp", "#pragma once\nvoid f();\n"},
                             {"wrap.hpp", "#pragma once\n#include \"child.hpp\"\n"},
                             {"main.cpp", main}});
    };
    const std::string branch = "#if A\n#include \"wrap.hpp\"\n#endif\n";
    const std::string plain = "#include \"wrap.hpp\"\n";
    const std::string run = "void run() { f(); }\n";
    EXPECT_EQ(at(branch + plain + run), Targets{"child.hpp:2"});
    EXPECT_EQ(at(branch + run + plain), Targets{"? child.hpp:2"});
}

// An `#include` names any file, and what a file of another language imports is under no `#if`.
TEST(CppVisits, AnIncludedFileOfAnotherLanguageMayImport) {
    EXPECT_EQ(targets(Files{{"f.hpp", "void f();\n"},
                            {"other.py", "x = 1\n"},
                            {"table.py", "import other\n"},
                            {"main.cpp", "#include \"table.py\"\n#include \"f.hpp\"\n"
                                         "void run() { f(); }\n"}}),
              Targets{"f.hpp:1"});
}

// Each stretch of text between two `#include`s is kept, so they are bounded; a unit cut short
// there proves nothing.
TEST(CppVisits, AUnitOfTooManyLinesIsADoubt) {
    const auto at = [](int lines) {
        std::string wide;
        for (int i = 0; i < lines; ++i) {
            wide += "#include \"f.hpp\"\n";
        }
        std::string main;
        for (int i = 0; i < 1000; ++i) {
            main += "#include \"wide.hpp\"\n";
        }
        return targets(Files{{"f.hpp", "#pragma once\nvoid f();\n"},
                             {"wide.hpp", wide},
                             {"main.cpp", main + "void run() { f(); }\n"}});
    };
    EXPECT_EQ(at(3), Targets{"f.hpp:2"});
    EXPECT_EQ(at(300), Targets{"? f.hpp:2"});
}

/// `g` answers what a fresh graph of `files` would.
void expect_fresh(const CodeGraph& g, const Files& files) {
    CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(fresh, files);
    EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
}

// outer.hpp's new includes are not resolved yet when leaf.hpp goes.
TEST(CppVisits, AHeaderRemovedAfterAnIncluderWasSavedReachesTheRoot) {
    Files files{{"leaf.hpp", "#pragma once\nusing namespace lib;\n"},
                {"middle.hpp", "#pragma once\n#include \"leaf.hpp\"\n"},
                {"outer.hpp", "#pragma once\n#include \"middle.hpp\"\n"},
                {"app.cpp", "namespace lib { void f(); }\n#include \"outer.hpp\"\n"
                            "void run() { f(); }\n"}};
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_EQ(targets(g, "app.cpp:run"), Targets{"app.cpp:1"});
    files["outer.hpp"] += "int other;\n";
    test::feed(g, "outer.hpp", files["outer.hpp"]);
    g.remove("leaf.hpp");
    files.erase("leaf.hpp");
    g.settle();
    expect_fresh(g, files);
}

// The directive moves from `b::c` out to `b`: same text, same order.
TEST(CppVisits, AStatementThatMovesToAnotherNamespaceReachesIncluders) {
    for (const std::string statement : {"using namespace a;", "using a::f;", "namespace n = a;"}) {
        SCOPED_TRACE(statement);
        const std::string call = statement.starts_with("namespace") ? "n::f" : "f";
        Files files{
            {"use.hpp", "#pragma once\nnamespace a { void f(); }\nnamespace b {\n"
                        "namespace c { " +
                            statement + " }\n}\n"},
            {"main.cpp", "#include \"use.hpp\"\nnamespace b { void run() { " + call + "(); } }\n"}};
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        files["use.hpp"] = "#pragma once\nnamespace a { void f(); }\nnamespace b {\n"
                           "namespace c { } " +
                           statement + "\n}\n";
        test::feed(g, "use.hpp", files["use.hpp"]);
        g.settle();
        EXPECT_EQ(targets(g, "main.cpp:b::run"), Targets{"use.hpp:2"});
        expect_fresh(g, files);
    }
}

// What an `#if` holds is in the signature, nested or not.
TEST(CppVisits, ADefinitionThatEntersAnIfReachesIncluders) {
    const std::string head = "#pragma once\n#if A\n#if B\nint x;\n#endif\n";
    Files files{{"f.hpp", head + "#endif\nvoid f();\n"},
                {"main.cpp", "#include \"f.hpp\"\nvoid run() { f(); }\n"}};
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"f.hpp:7"});
    files["f.hpp"] = head + "void f();\n#endif\n";
    test::feed(g, "f.hpp", files["f.hpp"]);
    g.settle();
    EXPECT_EQ(targets(g), Targets{"? f.hpp:6"});
    expect_fresh(g, files);
}

} // namespace
