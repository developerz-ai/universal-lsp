// Limits #256 lists, fixed: each test is named for one, and fails if it comes
// back. What is left open is in docs/analysis/known-limits.md.
#include "cpp_targets.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

// #256: a function called where it is written runs before what follows: the
// function assigned later is not what it calls. One that runs later may be.
TEST(KnownLimits, AFunctionCalledAtOnceSeesNoLaterAssignment) {
    const auto calls = [](const std::string& body) {
        const auto found = edges({{"a.ts", "function pick() { return () => 2; }\n"
                                           "function use() {\n  let run = pick();\n" +
                                               body + "  run = () => 1;\n}\n"}});
        return found.find("-calls[resolved]-> a.ts:use.run\n") != std::string::npos;
    };
    for (const std::string now :
         {"  run();\n", "  (() => run())();\n", "  (function () { run(); })();\n",
          "  (() => { (() => run())(); })();\n", "  (async () => { run(); })();\n",
          "  (async () => { run(); (async () => { await 0; })(); })();\n",
          "  (async () => { run(); await 0; })();\n", "  (async () => { await run(); })();\n",
          "  (async () => { const v = await run(); })();\n",
          "  (async () => { if (x) { run(); } while (x) { await 0; } })();\n"}) {
        EXPECT_FALSE(calls(now)) << now;
    }
    // After an async function's `await`, or in a loop that awaits, the rest runs
    // later; a generator's body runs at `next()`.
    for (const std::string later :
         {"  const f = () => run();\n", "  setTimeout(() => run());\n",
          "  (() => () => run())();\n", "  wrap(() => run())();\n",
          "  (async () => { await 0; run(); })();\n",
          "  (async function () { await 0; run(); })();\n",
          "  (async () => { for await (const x of xs) {} run(); })();\n",
          "  (function* () { run(); })();\n",
          "  (async () => { while (x) { run(); await 0; } })();\n",
          "  (async () => { await 0; (() => run())(); })();\n",
          "  (async () => { while (x) { await 0; } run(); })();\n",
          // A destructuring default runs after the value it destructures.
          "  (async () => { const {v = run()} = await Promise.resolve({}); })();\n",
          "  (async () => { await (await 0, run()); })();\n"}) {
        EXPECT_TRUE(calls(later)) << later;
    }
}

// #256: a raw string holds no directive, even on a line of its own: the
// overload's arity is read as for any default value.
TEST(KnownLimits, ARawStringInADefaultValueHoldsNoDirective) {
    for (const std::string text : {"R\"(\n#if 0\n#endif\n)\"", "R\"x(\n  #ifdef A\n#endif)x\""}) {
        EXPECT_EQ(test::targets_in("void f(int, int);\nvoid f(const char* s = " + text +
                                   ");\nvoid run() { f(1, 2); }\n"),
                  test::Targets{"main.cpp:1"})
            << text;
    }
    // #388: nor a comma, a bracket, a comment or an end of the list.
    for (const std::string text :
         {"R\"(a, b)\"", "R\"(, int c)\"", "R\"x())\" ...)x\"", "u8R\"(/* , // )\"", "LR\"(\\\")\"",
          "R\"(a, b)\" R\"(c, d)\""}) {
        EXPECT_EQ(test::targets_in("void f(int, int);\nvoid f(const char* s = " + text +
                                   ");\nvoid run() { f(1, 2); }\nvoid one() { f(); }\n"),
                  test::Targets{"main.cpp:1"})
            << text;
        EXPECT_EQ(test::targets_in("void f(int, int);\nvoid f(const char* s = " + text +
                                       ");\nvoid run() { f(1, 2); }\nvoid one() { f(); }\n",
                                   "main.cpp:one"),
                  test::Targets{"main.cpp:2"})
            << text;
    }
    // A directive the list really holds still leaves the count unknown.
    EXPECT_EQ(
        test::targets_in("void f(int, int);\nvoid f(int a\n#if A\n, int b, int c\n#endif\n);\n"
                         "void run() { f(1, 2); }\n"),
        (test::Targets{"? main.cpp:1", "? main.cpp:2"}));
}

// #256: `sizeof(N::T)` is a value: `N` is no namespace of `Box<sizeof(N::T)>`.
TEST(KnownLimits, AValueTemplateArgumentAssociatesNoNamespace) {
    const std::string space = "namespace N { struct T {}; void g(Box<1>); void g(Box<4>); }\n";
    const std::string box = "template <int> struct Box {};\n";
    for (const std::string value : {"sizeof(N::T)", "alignof(N::T)", "sizeof(N::T) * 2"}) {
        auto text = box + space;
        text.append("void g(Box<4>);\nvoid run() { Box<").append(value).append("> b; g(b); }\n");
        EXPECT_EQ(test::targets_in(text), (test::Targets{"main.cpp:1", "main.cpp:2", "main.cpp:3"}))
            << value << ": `Box`, `N::T` and `::g`";
    }
    // A type argument does associate it.
    EXPECT_EQ(test::targets_in("template <class> struct Box {};\n"
                               "namespace N { struct T {}; void g(Box<T>); }\n"
                               "void run() { Box<N::T> b; g(b); }\n"),
              (test::Targets{"main.cpp:1", "main.cpp:2"}));
}

// #381: a parameter's default is an argument too. A value associates nothing,
// whatever namespace it is spelled with; a type does.
TEST(KnownLimits, ADefaultValueTemplateArgumentAssociatesNoNamespace) {
    const std::string space = "namespace N { struct T {}; constexpr int k = 1; }\n";
    for (const std::string value : {"4", "N::k", "sizeof(N::T)", "alignof(N::T)"}) {
        const auto text = space + "template <int V = " + value +
                          "> struct Box {};\nnamespace N { void g(Box<>); }\nvoid g(Box<>);\n"
                          "void run() { Box<> b; g(b); }\n";
        EXPECT_EQ(test::targets_in(text), (test::Targets{"main.cpp:2", "main.cpp:4"})) << value;
    }
}

// Pinned, docs/analysis/known-limits.md: `Box<>` is `Box<N::T>`, whose `N` is not
// asked, so a `g` in view that takes one argument is the only one seen.
TEST(KnownLimits, PinnedADefaultTypeTemplateArgumentAssociatesNoNamespace) {
    EXPECT_EQ(test::targets_in("namespace N { struct T {}; }\n"
                               "template <class V = N::T> struct Box {};\n"
                               "namespace N { void g(Box<>); }\nvoid g(int);\n"
                               "void run() { Box<> b; g(b); }\n"),
              (test::Targets{"main.cpp:2", "main.cpp:4"}));
}

// #256: a module the class includes stands before its superclass, so what is
// unknown among the superclass's ancestors puts no doubt on the module's answer.
TEST(KnownLimits, AModulesAnswerIsNotDoubtedForTheSuperclasses) {
    const auto found = [](const std::string& includes) {
        return edges(
            {{"root.rb", "class Root\n  def status\n  end\nend\n"},
             {"b.rb", "class Base < Root\n  include External\nend\n"},
             {"m.rb", "module M\n  def status\n  end\nend\n"},
             {"c.rb", "class C < Base\n" + includes + "  def go\n    status\n  end\nend\n"}});
    };
    const auto mine = found("  include M\n");
    EXPECT_NE(mine.find("c.rb:C::go -calls[resolved]-> m.rb:M::status\n"), std::string::npos)
        << mine;
    // An unknown module of the class itself may stand before `M`.
    const auto other = found("  include M\n  include Other\n");
    EXPECT_NE(other.find("c.rb:C::go -calls_candidate[heuristic of 1]-> m.rb:M::status\n"),
              std::string::npos)
        << other;
    // With no module answering, the superclass's answer keeps its doubt.
    const auto root = found("");
    EXPECT_NE(root.find("c.rb:C::go -calls_candidate[heuristic of 1]-> root.rb:Root::status\n"),
              std::string::npos)
        << root;
}

// #256: a record parameter handed to a base in another file is the record's
// property unless that base has one of its name: extraction keeps it, marked,
// and the resolver, which sees both files, asks the base.
TEST(KnownLimits, ARecordParameterHandedToABaseInAnotherFileIsAskedOfThatBase) {
    const std::string item = "record Item(int Id) : Base(Id) { int Get() { return this.Id; } }\n";
    const std::string set = "a.cs:Item.Get -reads[resolved]-> ";
    const auto lacking = edges({{"b.cs", "record Base(int Key);\n"}, {"a.cs", item}});
    EXPECT_NE(lacking.find(set + "a.cs:Item.Id\n"), std::string::npos) << lacking;
    for (const std::string having :
         {"record Base(int Id);\n", "record Base(int Key) { public int Id { get; set; } }\n"}) {
        const auto there = edges({{"b.cs", having}, {"a.cs", item}});
        EXPECT_NE(there.find(set + "b.cs:Base.Id\n"), std::string::npos) << having << there;
        EXPECT_EQ(there.find("-> a.cs:Item.Id"), std::string::npos) << having << there;
    }
    // Further up: the base's own base has it.
    const auto root = edges({{"r.cs", "record Root(int Id);\n"},
                             {"b.cs", "record Base(int Id) : Root(Id);\n"},
                             {"a.cs", item}});
    EXPECT_NE(root.find(set + "r.cs:Root.Id\n"), std::string::npos) << root;
    // A base nobody declares may have it: no answer is certain.
    const auto unknown = edges({{"a.cs", item}});
    EXPECT_EQ(unknown.find("[resolved]-> a.cs:Item.Id"), std::string::npos) << unknown;
    // The facts say the parameter waits on its base.
    const auto facts = test::extract("csharp", "record Item(int Id) : Base(Id);\n");
    const auto id = test::find_def(facts, "Item.Id");
    ASSERT_NE(id, extract::kNone);
    EXPECT_NE(facts.defs.modifiers[id] & extract::modifier::handed, 0U);
}

// #256: `package` reaches the targets of its own package and no other.
TEST(KnownLimits, AnotherPackagesPackageFunctionIsNotSeen) {
    const auto found = [](const std::string& app) {
        return edges({{"Pkg/Package.swift", "let package = 1\n"},
                      {"Pkg/Sources/Geometry/Shapes.swift", "package func f() {}\n"},
                      {app + "/Sources/App/main.swift", "import Geometry\nfunc use() { f() }\n"},
                      {"App/Package.swift", "let package = 1\n"}});
    };
    const auto other = found("App");
    EXPECT_EQ(other.find("Shapes.swift:f"), std::string::npos) << other;
    const auto same = found("Pkg");
    EXPECT_NE(same.find("Pkg/Sources/App/main.swift:use -calls[resolved]-> "
                        "Pkg/Sources/Geometry/Shapes.swift:f\n"),
              std::string::npos)
        << same;
    const auto facts = test::extract("swift", "package func f() {}\n");
    EXPECT_EQ(facts.defs.visibility[test::find_def(facts, "f")], extract::Visibility::package);
}

// `class App extends lib.Base`: a field `Repo` the unindexed base may declare is
// not known, so `Repo.create()` is read as the class (JLS 6.5.2 would take the
// field). Indexed bases and static imports are checked (static_receivers_test).
TEST(KnownLimits, PinnedAFieldAnExternalBaseMayDeclareIsNotSeen) {
    const auto found = edges(
        {{"src/shop/Repo.java",
          "package shop;\npublic class Repo { public static Repo create() { return null; } }\n"},
         {"src/shop/App.java", "package shop;\nimport lib.Base;\nclass App extends Base {\n"
                               "  void run() { Repo.create(); }\n}\n"}});
    EXPECT_NE(found.find("src/shop/App.java:App.run -calls[resolved]-> "
                         "src/shop/Repo.java:Repo.create\n"),
              std::string::npos)
        << found;
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

Files java_enums(std::string use) {
    return {{"a/Color.java", "package a;\npublic enum Color { ON, OFF }\n"},
            {"a/Mode.java", "package a;\npublic enum Mode { ON, OFF }\n"},
            {"a/Lamp.java", "package a;\npublic class Lamp {\n  public enum State { ON, OFF }\n"
                            "  public State state() { return State.OFF; }\n}\n"},
            {"a/Use.java", std::move(use)}};
}

TEST(KnownLimits, PinnedJavaLabelsOverANestedEnumAMethodReturnsAreCandidates) {
    // Known limit: Tier 3 does not carry a nested type's name (`State state()`,
    // in another file or this one), so a switch over what such a method returns
    // keeps its labels candidates; never a certain edge to the wrong enum.
    const auto found =
        edges(java_enums("package a;\nclass Use {\n"
                         "  enum Level { LOW, ON }\n  Level level() { return null; }\n"
                         "  int via(Lamp lamp) { return switch (lamp.state()) { "
                         "case ON -> 1; default -> 0; }; }\n"
                         "  int own() { return switch (level()) { case LOW -> 1; "
                         "default -> 0; }; }\n}\n"));
    expect(found,
           "a/Use.java:Use.via -reads_candidate[heuristic of 4]-> a/Lamp.java:Lamp.State.ON");
    expect(found, "a/Use.java:Use.own -reads_candidate[heuristic of 1]-> a/Use.java:Use.Level.LOW");
    expect_no(found, "Use.via -reads[");
    expect_no(found, "Use.own -reads[");
}

TEST(KnownLimits, PinnedAPythonAttributeOnlyAssignedIsNoDefinition) {
    const auto found = edges({{"shop.py", "class Store:\n    def put(self): pass\n\n"
                                          "class Repo:\n    limit = 1\n"
                                          "    def __init__(self):\n"
                                          "        self.store = Store()\n\n"
                                          "    def run(self):\n"
                                          "        self.store.put()\n"
                                          "        return self.limit\n"}});
    EXPECT_EQ(found.find("shop.py:Repo.store"), std::string::npos) << found;
    // What the class body declares is one, and the attribute's type is known.
    expect(found, "shop.py:Repo.run -reads[resolved]-> shop.py:Repo.limit");
    expect(found, "shop.py:Repo.run -calls[resolved]-> shop.py:Store.put");
}

} // namespace
