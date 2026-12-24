// What one save re-resolves: nothing when it only shifts text, and never too
// little. Each test compares the updated graph with one built afresh.
#include "cpp_targets.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

class Saves {
public:
    explicit Saves(Files files) : files_(std::move(files)) { test::load(graph_, files_); }

    /// Saves `path` as `text`; how many files resolved again.
    std::uint64_t save(const std::string& path, const std::string& text) {
        const auto before = graph_.resolver().stats().files_resolved;
        files_[path] = text;
        test::feed(graph_, path, text);
        graph_.settle();
        CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, files_);
        EXPECT_EQ(graph_.dump_edges(), fresh.dump_edges()) << path << ":\n" << text;
        return graph_.resolver().stats().files_resolved - before;
    }

    std::string edges() const { return test::reference_edges(graph_); }

private:
    Files files_;
    CodeGraph graph_{ulsp::analysis::parse::LanguageRegistry::builtin()};
};

TEST(Saves, ACommentResolvesNothingAgain) {
    const Files originals{
        {"a.cpp",
         "#include \"a.hpp\"\nint use() {\n  return lib::f();\n}\nint last() { return use(); }\n"},
        {"a.py", "from b import f\ndef use():\n    return f()\n\ndef last(): use()\n"},
        {"a.ts", "import { f } from './b';\nfunction use() {\n  return f();\n}\nuse();\n"},
        {"A.java", "class A {\n  void use() {\n    last();\n  }\n  void last() {}\n}\n"},
        {"a.rb", "def top\nend\nclass A\n  def use\n    last\n  end\n  def last\n  end\nend\n"}};
    for (const auto& [path, text] : originals) {
        SCOPED_TRACE(path);
        const std::string mark = path.ends_with("py") || path.ends_with("rb") ? "#" : "//";
        Saves project({{"a.hpp", "#pragma once\nnamespace lib { int f(); }\n"},
                       {"b.py", "def f(): pass\n"},
                       {"b.ts", "export function f() {}\n"},
                       {path, text}});
        const auto edges = project.edges();
        ASSERT_NE(edges, "");
        // At the top, in the middle, at the end; then reworded; then gone.
        const auto middle = text.find('\n', text.find("use")) + 1;
        for (const std::size_t at : {std::size_t{0}, middle, text.size()}) {
            auto said = text;
            said.insert(at, mark + " a remark\n");
            EXPECT_EQ(project.save(path, said), 0U);
            said = text;
            said.insert(at, mark + " a longer remark\n\n");
            EXPECT_EQ(project.save(path, said), 0U);
            EXPECT_EQ(project.save(path, text), 0U);
        }
        EXPECT_EQ(project.edges(), edges);
    }
}

// It brings no name of the workspace's: who reads the file's classes reads what it did.
TEST(Saves, AnImportOfAnothersCodeResolvesNoOtherFileAgain) {
    const std::vector<std::pair<Files, std::string>> projects{
        {{{"Low.cs", "using M;\nclass Low : Mid { void Go() { Hit(); } }\n"},
          {"Mid.cs", "namespace M {\npublic class Base { public void Hit() {} }\n"
                     "public class Mid : Base { public Base B; }\n}\n"}},
         "using System.Linq;\n"},
        {{{"Low.kt", "class Low : Mid() {\n    fun go() { hit() }\n}\n"},
          {"Mid.kt", "open class Base { fun hit() {} }\nopen class Mid : Base()\n"}},
         "import kotlin.math.*\n"},
        {{{"low.rb", "require_relative 'Mid'\nclass Low < Mid\n  def go; hit; end\nend\n"},
          {"Mid.rb", "class Base\n  def hit; end\nend\nclass Mid < Base\nend\n"}},
         "require 'json'\n"}};
    for (const auto& [files, import] : projects) {
        const auto mid = std::ranges::find_if(
            files, [](const auto& file) { return file.first.starts_with("Mid."); });
        SCOPED_TRACE(mid->first);
        Saves project(files);
        const auto edges = project.edges();
        ASSERT_NE(edges.find("calls[resolved]"), std::string::npos) << edges;
        EXPECT_EQ(project.save(mid->first, import + mid->second), 1U);
        EXPECT_EQ(project.save(mid->first, mid->second), 1U);
    }
}

TEST(Saves, ADocCommentResolvesNothingAgain) {
    const std::string text = "int f();\nint use() { return f(); }\n";
    Saves project({{"a.cpp", text}});
    EXPECT_EQ(project.save("a.cpp", "int f();\n/// Uses f.\nint use() { return f(); }\n"), 0U);
    EXPECT_EQ(project.save("a.cpp", "int f();\n/// Calls f, once.\nint use() { return f(); }\n"),
              0U);
    EXPECT_EQ(project.save("a.cpp", text), 0U);
}

TEST(Saves, MovingADeclarationPastAUseResolves) {
    // The same declarations and the same uses: only their order differs.
    const std::string lib =
        "#pragma once\nnamespace lib { void f(); }\nnamespace other { void f(); }\n";
    const std::string before = "#include \"lib.hpp\"\nusing namespace lib;\nvoid use() { f(); }\n";
    const std::string after = "#include \"lib.hpp\"\nvoid use() { f(); }\nusing namespace lib;\n";
    Saves project({{"lib.hpp", lib}, {"use.cpp", before}});
    EXPECT_NE(project.edges().find("calls[resolved]-> lib.hpp:lib::f"), std::string::npos);
    EXPECT_GE(project.save("use.cpp", after), 1U);
    EXPECT_EQ(project.edges().find("calls[resolved]"), std::string::npos) << project.edges();
}

// Only the end of the closure a variable lives in moves; no other offset does.
TEST(Saves, MovingTheEndOfAClosurePastAUseResolves) {
    const std::string head = "package p\ntype A struct{}\nfunc (A) Run() {}\ntype B struct{}\n"
                             "func (B) Run() {}\nfunc use(s A) {\n\tfunc() {\n\t\ts := B{}\n";
    Saves project({{"a.go", head + "\t}()\n\ts.Run()\n\t//x\n}\n"}});
    EXPECT_NE(project.edges().find("a.go:use -calls[resolved]-> a.go:A.Run"), std::string::npos)
        << project.edges();
    EXPECT_EQ(project.save("a.go", head + "\t//x\n\ts.Run()\n\t}()\n}\n"), 1U);
    EXPECT_NE(project.edges().find("a.go:use -calls[resolved]-> a.go:B.Run"), std::string::npos)
        << project.edges();
}

// An import reaches these files without spelling their names.
TEST(Saves, AnEntryPointThatComesOrGoesResolvesItsImporters) {
    struct Case {
        std::string importer;
        Files files;
        std::string entry;
        std::string text;
    };

    const std::vector<Case> cases{
        {"src/a.rs",
         {{"src/a.rs", "use crate::b::f;\npub fn use_it() { f(); }\n"},
          {"src/b.rs", "pub fn f() {}\n"}},
         "src/lib.rs",
         "mod a;\nmod b;\n"},
        {"app.ts",
         {{"app.ts", "import { f } from '@acme/built';\nf();\n"},
          {"packages/built/package.json", R"({"name": "@acme/built", "main": "./dist/entry.js"})"}},
         "packages/built/src/entry.ts",
         "export function f() {}\n"},
        {"cmd/main.go",
         {{"go.mod", "module example.com/kit/v5\n"},
          {"cmd/main.go",
           "package main\nimport \"example.com/kit/v5\"\nfunc main() { kit.F() }\n"}},
         "root.go",
         "package kit\nfunc F() {}\n"},
        {"lib/use.ex",
         {{"lib/use.ex",
           "defmodule Use do\n  alias Shop.Store\n  def all, do: Store.all()\nend\n"}},
         "lib/other_name.ex",
         "defmodule Shop.Store do\n  def all, do: []\nend\n"}};
    for (const auto& c : cases) {
        SCOPED_TRACE(c.entry);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, c.files);
        const auto without = g.dump_edges();
        test::feed(g, c.entry, c.text);
        g.settle();
        auto all = c.files;
        all[c.entry] = c.text;
        CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, all);
        EXPECT_EQ(g.dump_edges(), fresh.dump_edges());
        const auto imports = std::ranges::count_if(g.dump_edges(), [&](const std::string& e) {
            return e.starts_with(c.importer + " -imports[");
        });
        EXPECT_EQ(imports, 1);
        g.remove(c.entry);
        g.settle();
        EXPECT_EQ(g.dump_edges(), without);
    }
}

// Two headers define the class, neither in sight: the same one is chosen
// whichever was read first.
TEST(Saves, TheOrderFilesWereReadInDecidesNothing) {
    const std::string cls = "namespace geo { class Circle { double scale(); double area(); }; }\n";
    const std::string use = "double geo::Circle::area() { return scale(); }\n";
    const auto edges = [&](const std::vector<std::string>& order) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        for (const auto& header : order) {
            test::feed(g, header, cls);
        }
        test::feed(g, "use.cpp", use);
        g.settle();
        return g.dump_edges();
    };
    EXPECT_EQ(edges({"a.hpp", "b.hpp"}), edges({"b.hpp", "a.hpp"}));
}

TEST(Saves, ANameFirstDeclaredLaterIsFound) {
    Saves project({{"use.cpp", "#include \"lib.hpp\"\nvoid use() { unheard(); lib::other(); }\n"},
                   {"lib.hpp", "#pragma once\nnamespace lib {}\n"}});
    EXPECT_EQ(project.edges().find("use.cpp:use"), std::string::npos) << project.edges();
    project.save("lib.hpp", "#pragma once\nnamespace lib { void other(); }\nvoid unheard();\n");
    EXPECT_NE(project.edges().find("-> lib.hpp:unheard\n"), std::string::npos) << project.edges();
    EXPECT_NE(project.edges().find("-> lib.hpp:lib::other\n"), std::string::npos);
}

TEST(Saves, TwoEditsAtOnceAreResolved) {
    const std::string text = "def a(): pass\ndef b(): a()\ndef c(): b()\n";
    Saves project({{"a.py", text}});
    EXPECT_EQ(project.save("a.py", "# one\ndef a(): pass\n# two\ndef b(): a()\ndef c(): b()\n"),
              1U);
}

TEST(Saves, ANamespaceOpenedAgainReachesNoOtherFile) {
    const std::string lib = "#pragma once\nnamespace lib { void f(); }\n";
    Saves project({{"lib.hpp", lib},
                   {"one.cpp", "#include \"lib.hpp\"\nvoid one() { lib::f(); }\n"},
                   {"two.cpp", "#include \"lib.hpp\"\nvoid two() { lib::f(); }\n"}});
    EXPECT_EQ(project.save("lib.hpp", lib + "namespace lib { void g(); }\n"), 1U);
    EXPECT_EQ(project.save("lib.hpp", lib + "namespace lib {}\nnamespace lib {}\n"), 1U);
    EXPECT_EQ(project.save("lib.hpp", lib), 1U);
    // Its last block going is another matter.
    EXPECT_GE(project.save("lib.hpp", "#pragma once\n"), 3U);
}

// `app::lib` hides `::lib` from app, however empty it is.
TEST(Saves, ANewInnerNamespaceReachesOtherFiles) {
    const std::string hidden = "#pragma once\nnamespace app { namespace lib {} }\n";
    const std::string plain = "#pragma once\nnamespace app { }\n";
    const std::string maybe =
        "#pragma once\n#if A\nnamespace app { namespace lib {} }\n#endif\nnamespace app { }\n";
    const std::string certain = maybe + "namespace app { namespace lib {} }\n";
    const std::string call = "use.cpp:app::use -calls[resolved]-> use.cpp:lib::f\n";
    Saves project({{"inner.hpp", plain},
                   {"use.cpp", "#include \"inner.hpp\"\nnamespace lib { void f(); }\n"
                               "namespace app { void use() { lib::f(); } }\n"}});
    EXPECT_NE(project.edges().find(call), std::string::npos) << project.edges();
    EXPECT_EQ(project.save("inner.hpp", hidden), 2U);
    EXPECT_EQ(project.edges().find(call), std::string::npos) << project.edges();
    EXPECT_EQ(project.save("inner.hpp", plain), 2U);
    EXPECT_EQ(project.save("inner.hpp", maybe), 2U);
    EXPECT_EQ(project.save("inner.hpp", certain), 2U) << "in an #if, which block opens it matters";
    EXPECT_EQ(project.save("inner.hpp", maybe), 2U);
}

TEST(Saves, ANamespaceOpenedAgainAheadOfAnIncludeResolvesItsReaders) {
    const std::string inner = "#pragma once\nusing namespace lib;\n";
    const std::string late = "#pragma once\n#include \"inner.hpp\"\nnamespace lib { void f(); }\n";
    const std::string early =
        "#pragma once\nnamespace lib {}\n#include \"inner.hpp\"\nnamespace lib { void f(); }\n";
    Saves project({{"inner.hpp", inner},
                   {"lib.hpp", late},
                   {"use.cpp", "#include \"lib.hpp\"\nvoid use() { f(); }\n"}});
    EXPECT_GE(project.save("lib.hpp", early), 2U);
    EXPECT_GE(project.save("lib.hpp", late), 2U);
}

// `include M` and `include M if x` name the same base: whether it may not run
// changes what another file's call through it is sure of (M's `run`, or the
// superclass's).
TEST(Saves, AnIncludeThatComesToBeGuardedResolvesItsReaders) {
    const std::string plain = "class C < Base\n  include M\nend\n";
    const std::string guarded = "class C < Base\n  include M if enabled?\nend\n";
    Saves project({{"m.rb", "module M\n  def run\n  end\nend\n"},
                   {"base.rb", "class Base\n  def run\n  end\nend\n"},
                   {"c.rb", plain},
                   {"app.rb", "def go\n  C.new.run\nend\n"}});
    const std::string certain = "app.rb:go -calls[name_unique]-> m.rb:M::run\n";
    EXPECT_NE(project.edges().find(certain), std::string::npos) << project.edges();
    EXPECT_GE(project.save("c.rb", guarded), 2U);
    EXPECT_EQ(project.edges().find(certain), std::string::npos) << project.edges();
    EXPECT_GE(project.save("c.rb", plain), 2U);
    EXPECT_NE(project.edges().find(certain), std::string::npos) << project.edges();
}

// `extend M` moving from `A::C` to `B::C` names the same class and module: the
// class it extends is part of the base, so a reader of `A::C.new` (which M's
// `new` may answer) resolves again.
TEST(Saves, AnExtendMovingToAnotherClassOfTheSameNameResolvesItsReaders) {
    const std::string c = "  class C\n    def run\n    end\n  end\n";
    const std::string ec = "  class C\n    extend M\n    def run\n    end\n  end\n";
    const std::string in_a = "module A\n" + ec + "end\nmodule B\n" + c + "end\n";
    const std::string in_b = "module A\n" + c + "end\nmodule B\n" + ec + "end\n";
    Saves project({{"m.rb", "module M\n  def new\n  end\nend\n"},
                   {"c.rb", in_a},
                   {"app.rb", "def go\n  A::C.new.run\nend\n"}});
    const std::string made = "app.rb:go -calls[resolved]-> c.rb:A::C::run\n";
    EXPECT_EQ(project.edges().find(made), std::string::npos) << project.edges();
    project.save("c.rb", in_b);
    EXPECT_NE(project.edges().find(made), std::string::npos) << project.edges();
    project.save("c.rb", in_a);
}

// An `#undef` does what it does where it stands: among the `#if`s and the includes.
TEST(Saves, AnUndefThatMovesResolvesTheIncludersAgain) {
    const std::string use = "#include \"x.h\"\nint run(void) { return N; }\n";
    Saves guarded({{"x.h", "#define N 1\n#undef N\n#if A\n#endif\n"}, {"main.c", use}});
    guarded.save("x.h", "#define N 1\n#if A\n#undef N\n#endif\n");
    guarded.save("x.h", "#define N 1\n#undef N\n#if A\n#endif\n");
    Saves included(
        {{"y.h", "#define N 2\n"}, {"x.h", "#undef N\n#include \"y.h\"\n"}, {"main.c", use}});
    const std::string meant = "main.c:run -reads[resolved]-> y.h:N\n";
    EXPECT_NE(included.edges().find(meant), std::string::npos) << included.edges();
    included.save("x.h", "#include \"y.h\"\n#undef N\n");
    EXPECT_EQ(included.edges().find(meant), std::string::npos) << included.edges();
}

// Of two structs of one tag a typedef has the one it defines, whichever comes first: `T` is
// another definition's then.
TEST(Saves, ATypedefWhoseStructIsAnotherOneResolvesTheIncludersAgain) {
    const std::string defines = "typedef struct S { int a; } T;\n";
    const std::string beside = "union S { int a; };\n";
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"x.h", defines + beside},
                   {"a.c", "#include \"x.h\"\nint run(T *t) { return t->a; }\n"}});
    EXPECT_EQ(test::targets(g, "a.c:run"), test::Targets{"x.h:1"});
    test::feed(g, "x.h", beside + defines); // both are `S.a`: by line, not by name
    g.settle();
    EXPECT_EQ(test::targets(g, "a.c:run"), test::Targets{"x.h:2"});
}

// What a module calls its own for others is in none of its definitions.
TEST(Saves, AnExportClauseThatChangesResolvesTheImportersAgain) {
    Saves project({{"x.ts", "function a() {}\nfunction b() {}\nexport { a as run };\n"},
                   {"y.ts", "import { run } from './x';\nexport { run as go };\n"},
                   {"z.ts", "import { go } from './y';\nfunction use() { go(); }\n"}});
    EXPECT_NE(project.edges().find("z.ts:use -calls[resolved]-> x.ts:a\n"), std::string::npos)
        << project.edges();
    project.save("x.ts", "function a() {}\nfunction b() {}\nexport { b as run };\n");
    EXPECT_NE(project.edges().find("z.ts:use -calls[resolved]-> x.ts:b\n"), std::string::npos)
        << project.edges();
    project.save("y.ts", "import { run } from './x';\nexport { run as other };\n");
    EXPECT_EQ(project.edges().find("z.ts:use -calls[resolved]"), std::string::npos)
        << project.edges();
}

// So does a `#define`: the later one is meant, and an include nobody can read may end it.
TEST(Saves, ADefineThatMovesOverAnIncludeResolvesTheIncludersAgain) {
    const std::string use = "#include \"x.h\"\nint run(void) { return N; }\n";
    for (const std::string include : {"#include \"y.h\"\n", "#include CONFIG_H\n"}) {
        Saves project({{"y.h", "#undef N\n#define N 2\n"},
                       {"x.h", "#define N 1\n" + include},
                       {"main.c", use}});
        const std::string own = "main.c:run -reads[resolved]-> x.h:N\n";
        EXPECT_EQ(project.edges().find(own), std::string::npos) << project.edges();
        project.save("x.h", include + "#undef N\n#define N 1\n");
        project.save("x.h", "#undef N\n#define N 1\n" + include);
        EXPECT_EQ(project.edges().find(own), std::string::npos) << project.edges();
        project.save("x.h", include + "#undef N\n#define N 1\n");
        EXPECT_NE(project.edges().find(own), std::string::npos) << project.edges();
    }
}

TEST(Saves, AMacroThatMakesAnotherNameResolvesItsArgumentsAgain) {
    Saves project({{"x.h", "int port;\n#define GET(x) SAME(x)\n#define SAME(x) (x)\n"},
                   {"main.c", "#include \"x.h\"\nint run(void) { return GET(port); }\n"}});
    const std::string port = "-> x.h:port";
    EXPECT_NE(project.edges().find(port), std::string::npos) << project.edges();
    project.save("x.h", "int port;\n#define GET(x) SAME(x)\n#define SAME(x) #x\n");
    EXPECT_EQ(project.edges().find(port), std::string::npos) << project.edges();
    project.save("x.h", "int port;\n#define GET(x) OTHER(x)\n#define SAME(x) #x\n");
    EXPECT_NE(project.edges().find(port), std::string::npos) << project.edges();
}

// `enum color` and `color` are two names, whichever of them the definition has.
TEST(Saves, ATagThatBecomesATypedefResolvesItsUsersAgain) {
    for (const std::string body : {"enum%{ RED }", "struct%{ int n; }"}) {
        const auto spelled = [&](const std::string& tag, const std::string& after) {
            auto out = body;
            return out.replace(out.find('%'), 1, tag) + after;
        };
        const auto key = body.substr(0, body.find('%'));
        Saves project({{"x.h", spelled(" color ", ";\n")},
                       {"main.c", "#include \"x.h\"\nvoid tag(void) { " + key +
                                      " color d; }\nvoid name(void) { color c; }\n"}});
        project.save("x.h", "typedef " + spelled(" ", " color;\n"));
        project.save("x.h", "typedef " + spelled(" color ", " color;\n"));
        project.save("x.h", spelled(" color ", ";\n"));
    }
}

// One answer serves a whole function only while nothing in it says otherwise.
TEST(SharedAnswers, ALocalDeclaredBetweenTwoUsesParts) {
    const auto edges = [](const std::string& body) {
        return Saves({{"a.cpp", "int count();\nstruct Store { int size(); };\n"
                                "int use() {\n" +
                                    body + "}\n"}})
            .edges();
    };
    const std::string call = "a.cpp:use -calls[resolved]-> a.cpp:count\n";
    EXPECT_NE(edges("  count();\n  count();\n").find(call), std::string::npos);
    EXPECT_NE(edges("  count();\n  auto count = [] { return 1; };\n  count();\n").find(call),
              std::string::npos);
    EXPECT_EQ(edges("  auto count = [] { return 1; };\n  count();\n  count();\n").find(call),
              std::string::npos);
}

// A local hides the name without an edge of its own: the later use is unresolved.
TEST(SharedAnswers, AUseAfterTheLocalIsTheLocals) {
    const auto parked = [](const std::string& body) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.cpp", "int count();\nint use() {\n" + body + "}\n"}});
        return g.resolver().stats().parked;
    };
    EXPECT_EQ(parked("  count();\n  return count();\n"), 0U);
    EXPECT_EQ(parked("  count();\n  auto count = [] { return 1; };\n  return count();\n"), 1U);
}

TEST(SharedAnswers, TheArgumentsOfACallPart) {
    const std::string code = "namespace a { struct T {}; void g(T); }\nvoid g(int);\n"
                             "void use(int n, a::T t) {\n";
    const auto found = Saves({{"a.cpp", code + "  g(n);\n  g(t);\n}\n"}}).edges();
    EXPECT_NE(found.find("-> a.cpp:a::g\n"), std::string::npos) << found;
}

TEST(SharedAnswers, AUsingInAFunctionParts) {
    const auto found = Saves({{"a.cpp", "namespace lib { void f(); }\nvoid f();\n"
                                        "void use() {\n  f();\n  { using lib::f; f(); }\n}\n"}})
                           .edges();
    EXPECT_NE(found.find("-> a.cpp:lib::f\n"), std::string::npos) << found;
    EXPECT_NE(found.find("-> a.cpp:f\n"), std::string::npos) << found;
}

} // namespace
