// Include changes re-resolve dependents, and a closure past its budget proves nothing.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(ResolveIncludes, HeaderConflictingIncludeRootsAreNotCertain) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"shared.hpp", "#include <api.hpp>\n"},
         {"a/api.hpp", "struct A {};\n"},
         {"b/api.hpp", "struct B {};\n"},
         {"one.cpp", "#include \"shared.hpp\"\n"},
         {"two.cpp", "#include \"shared.hpp\"\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"one.cpp","command":"c++ -Ia -Ib one.cpp"},{"directory":"/ws","file":"two.cpp","command":"c++ -Ib -Ia two.cpp"}])"}});
    EXPECT_FALSE(has_edge(g, "shared.hpp -imports[resolved]-> a/api.hpp"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "shared.hpp -imports[resolved]-> b/api.hpp"))
        << test::reference_edges(g);
}

TEST(ResolveIncludes, MissingCompileEntryMatchIsNotCertain) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"shared.hpp", "#include <api.hpp>\n"},
         {"a/api.hpp", "struct A {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"one.cpp","command":"c++ -Ia one.cpp"},{"directory":"/ws","file":"two.cpp","command":"c++ -Ib two.cpp"}])"}});
    EXPECT_FALSE(has_edge(g, "shared.hpp -imports[resolved]-> a/api.hpp"));
}

TEST(ResolveIncludes, ExternalRootBeforeWorkspaceRootIsNotCertain) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct A {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","command":"c++ -I/opt/vendor -Iinclude main.cpp"}])"}});
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, HeaderMapOptionCanPrecedeWorkspaceSearchRoot) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Workspace {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["clang++","-Ivendor.hmap","-Iinclude","main.cpp"]}])"}});
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, ShellExpandedSearchRootIsNotCertain) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Workspace {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","command":"c++ -I$VENDOR -Iinclude main.cpp"}])"}});
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, EscapedSpacesInCommandPreserveSearchRoots) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"vendor dir/api.hpp", "struct Vendor {};\n"},
         {"include/api.hpp", "struct Workspace {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","command":"env -i c++ -Ivendor\\ dir -Iinclude main.cpp"}])"}});
    EXPECT_TRUE(has_edge(g, "main.cpp -imports[resolved]-> vendor dir/api.hpp"));
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, ResponseFileCanContainEarlierSearchRoots) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Workspace {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["c++","@flags.rsp","-Iinclude","main.cpp"]}])"}});
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, ExternalCompileDirectoryDoesNotBecomeWorkspaceRoot) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Workspace {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/opt/build","file":"/ws/main.cpp","command":"c++ -Iinclude /ws/main.cpp"}])"}});
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> include/api.hpp"));
}

TEST(ResolveIncludes, DuplicateSystemRootKeepsSystemPriority) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"system/api.hpp", "struct System {};\n"},
         {"ordinary/api.hpp", "struct Ordinary {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","command":"env -i c++ -Isystem -Iordinary -isystem system main.cpp"}])"}});
    EXPECT_TRUE(has_edge(g, "main.cpp -imports[resolved]-> ordinary/api.hpp"));
    EXPECT_FALSE(has_edge(g, "main.cpp -imports[resolved]-> system/api.hpp"));
}

TEST(ResolveIncludes, CompilerSearchGroupsOverrideFlagOrder) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"angle.cpp", "#include <api.hpp>\n"},
         {"quote.cpp", "#include \"api.hpp\"\n"},
         {"ordinary/api.hpp", "struct Ordinary {};\n"},
         {"quoted/api.hpp", "struct Quoted {};\n"},
         {"system/api.hpp", "struct System {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"angle.cpp","command":"env -i c++ -iquote quoted -isystem system -Iordinary angle.cpp"},{"directory":"/ws","file":"quote.cpp","command":"env -i c++ -Iordinary -iquote quoted -isystem system quote.cpp"}])"}});
    EXPECT_TRUE(has_edge(g, "angle.cpp -imports[resolved]-> ordinary/api.hpp"));
    EXPECT_TRUE(has_edge(g, "quote.cpp -imports[resolved]-> quoted/api.hpp"));
    EXPECT_FALSE(has_edge(g, "angle.cpp -imports[resolved]-> quoted/api.hpp"));
    EXPECT_FALSE(has_edge(g, "quote.cpp -imports[resolved]-> ordinary/api.hpp"));
}

TEST(ResolveIncludes, AngledHeadersRequireConfiguredSearchRoots) {
    const Files files{{"src/main.cpp", "#include <boost/x.hpp>\n"},
                      {"src/boost/x.hpp", "struct Local {};\n"},
                      {"include/boost/x.hpp", "struct Included {};\n"},
                      {"boost/x.hpp", "struct Root {};\n"}};
    CodeGraph unconfigured(test::kFixtureRoot);
    test::load(unconfigured, files);
    EXPECT_EQ(test::reference_edges(unconfigured), "");

    auto configured = files;
    configured["compile_commands.json"] =
        R"([{"directory":"/ws","file":"src/main.cpp","command":"env -i c++ -Iinclude src/main.cpp"}])";
    CodeGraph g(test::kFixtureRoot);
    test::load(g, configured);
    EXPECT_TRUE(has_edge(g, "src/main.cpp -imports[resolved]-> include/boost/x.hpp"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "src/main.cpp -imports[resolved]-> src/boost/x.hpp"));
    EXPECT_FALSE(has_edge(g, "src/main.cpp -imports[resolved]-> boost/x.hpp"));
}

TEST(ResolveIncludes, QuotedHeadersSearchTheIncludersDirectoryFirst) {
    CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"src/main.cpp", "#include \"boost/x.hpp\"\n"},
         {"src/boost/x.hpp", "struct Local {};\n"},
         {"include/boost/x.hpp", "struct Included {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"src/main.cpp","command":"c++ -Iinclude src/main.cpp"}])"}});
    EXPECT_TRUE(has_edge(g, "src/main.cpp -imports[resolved]-> src/boost/x.hpp"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "src/main.cpp -imports[resolved]-> include/boost/x.hpp"));
}

/// The incrementally updated graph answers what a fresh one would.
void expect_fresh(const CodeGraph& g, const Files& files) {
    CodeGraph fresh;
    test::load(fresh, files);
    EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
}

/// main.cpp reaches use.hpp through two other headers.
Files project(const std::string& use) {
    return {{"lib.hpp", "#pragma once\nnamespace lib { void f(); class Store {}; }\n"
                        "namespace other { void f(); class Store {}; }\n"},
            {"use.hpp", use},
            {"inner.hpp", "#pragma once\n#include \"use.hpp\"\n"},
            {"outer.hpp", "#pragma once\n#include \"inner.hpp\"\n"},
            {"main.cpp", "#include \"lib.hpp\"\n#include \"outer.hpp\"\n"
                         "void run(const Store&) { f(); }\n"}};
}

const std::string kCallsLib = "main.cpp:run -calls[resolved]-> lib.hpp:lib::f";
const std::string kCallsOther = "main.cpp:run -calls[resolved]-> lib.hpp:other::f";

TEST(ResolveIncludes, EditingAHeaderDirectiveReachesTransitiveIncluders) {
    struct Edit {
        const char* before;
        const char* after;
        bool certain_after;
    };

    for (const auto& [before, after, certain] :
         {Edit{"using namespace lib;\n", "using namespace other;\n", true},
          Edit{"using namespace lib;\n", "using namespace lib;\nusing namespace other;\n", false},
          Edit{"using lib::f;\n", "using other::f;\n", true},
          Edit{"namespace fs = lib;\nusing namespace fs;\n",
               "namespace fs = other;\nusing namespace fs;\n", true},
          Edit{"using namespace lib;\n", "#if ON\nusing namespace lib;\n#endif\n", false},
          Edit{"using namespace lib;\n", "\n", false}}) {
        SCOPED_TRACE(std::string(before) + "->\n" + after);
        CodeGraph g;
        auto files = project(before);
        test::load(g, files);
        ASSERT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
        files["use.hpp"] = after;
        test::feed(g, "use.hpp", after);
        g.settle();
        EXPECT_FALSE(has_edge(g, kCallsLib)) << test::reference_edges(g);
        EXPECT_EQ(has_edge(g, kCallsOther), certain) << test::reference_edges(g);
        expect_fresh(g, files);
        files["use.hpp"] = before;
        test::feed(g, "use.hpp", before);
        g.settle();
        EXPECT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
        expect_fresh(g, files);
    }
}

TEST(ResolveIncludes, AnIncludeOfNothingHereResolvesNoIncluderAgain) {
    CodeGraph g;
    auto files = project("using namespace lib;\n");
    test::load(g, files);
    const auto save = [&](const std::string& text) {
        const auto before = g.resolver().stats().files_resolved;
        files["use.hpp"] = text;
        test::feed(g, "use.hpp", text);
        g.settle();
        expect_fresh(g, files);
        return g.resolver().stats().files_resolved - before;
    };
    EXPECT_EQ(save("#include <optional>\nusing namespace lib;\n"), 1U);
    // The file it names arriving is another matter.
    files["optional.hpp"] = "#pragma once\nnamespace more { void f(); }\nusing namespace more;\n";
    test::feed(g, "optional.hpp", files["optional.hpp"]);
    g.settle();
    EXPECT_GT(save("#include \"optional.hpp\"\nusing namespace lib;\n"), 1U);
}

TEST(ResolveIncludes, AnIncludedFileArrivingLateReachesTransitiveIncluders) {
    CodeGraph g;
    auto files = project("#include \"late.hpp\"\n");
    test::load(g, files);
    ASSERT_FALSE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    files["late.hpp"] = "#pragma once\nusing namespace lib;\n";
    test::feed(g, "late.hpp", files["late.hpp"]);
    g.settle();
    EXPECT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    expect_fresh(g, files);
}

TEST(ResolveIncludes, EditingAHeaderMacroReachesTransitiveIncluders) {
    CodeGraph g;
    const std::string plain = "using namespace lib;\n";
    auto files = project(plain);
    test::load(g, files);
    const std::string type = "main.cpp:run -references[resolved]-> lib.hpp:lib::Store";
    ASSERT_TRUE(has_edge(g, type)) << test::reference_edges(g);
    // A macro of the name itself, and one of the namespace the path to it goes through.
    for (const std::string macro : {"#define Store Other\n", "#define lib other\n"}) {
        SCOPED_TRACE(macro);
        files["use.hpp"] = macro + plain;
        test::feed(g, "use.hpp", files["use.hpp"]);
        g.settle();
        EXPECT_FALSE(has_edge(g, type)) << test::reference_edges(g);
        expect_fresh(g, files);
        files["use.hpp"] = plain;
        test::feed(g, "use.hpp", plain);
        g.settle();
        EXPECT_TRUE(has_edge(g, type)) << test::reference_edges(g);
    }
}

TEST(ResolveIncludes, DeletingAHeaderReachesTransitiveIncluders) {
    CodeGraph g;
    auto files = project("using namespace lib;\n");
    test::load(g, files);
    ASSERT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    g.remove("use.hpp");
    g.settle();
    files.erase("use.hpp");
    EXPECT_FALSE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    expect_fresh(g, files);
}

TEST(ResolveIncludes, ALateHeaderReachesTransitiveIncluders) {
    CodeGraph g;
    auto files = project("using namespace lib;\n");
    const auto late = files.at("use.hpp");
    files.erase("use.hpp");
    test::load(g, files);
    ASSERT_FALSE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    test::feed(g, "use.hpp", late);
    g.settle();
    files["use.hpp"] = late;
    EXPECT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
    expect_fresh(g, files);
}

// An intermediate header that starts or stops including, and one that moves
// its #include across a declaration.
TEST(ResolveIncludes, AnIncludeEditReachesTransitiveIncluders) {
    CodeGraph g;
    auto files = project("using lib::f;\n");
    test::load(g, files);
    ASSERT_TRUE(has_edge(g, kCallsLib));
    for (const std::string inner :
         {"#pragma once\n", "#pragma once\n#include \"use.hpp\"\n",
          "#pragma once\nnamespace lib { void f(int); }\n#include \"use.hpp\"\n",
          "#pragma once\n#include \"use.hpp\"\nnamespace lib { void f(int); }\n"}) {
        SCOPED_TRACE(inner);
        files["inner.hpp"] = inner;
        test::feed(g, "inner.hpp", inner);
        g.settle();
        expect_fresh(g, files);
    }
    EXPECT_TRUE(has_edge(g, kCallsLib)) << test::reference_edges(g);
}

// #154 under edits: the parameter appears, is renamed away, and the class of
// its name arrives after it was resolved.
TEST(ResolveIncludes, TemplateParametersFollowEdits) {
    CodeGraph g;
    const std::string hidden = "template <class Fn> void each(Fn fn) { fn.run(); }\n";
    const std::string shown = "template <class F> void each(Fn fn) { fn.run(); }\n";
    Files files{{"store.hpp", "#include \"fn.hpp\"\n" + hidden}};
    test::load(g, files);
    files["fn.hpp"] = "#pragma once\nclass Fn { public: void run(); };\n";
    test::feed(g, "fn.hpp", files["fn.hpp"]);
    g.settle();
    const std::string edge = "store.hpp:each -references[resolved]-> fn.hpp:Fn";
    EXPECT_EQ(test::reference_edges(g).find("store.hpp:each"), std::string::npos)
        << test::reference_edges(g);
    for (const auto& [text, resolved] : {std::pair{shown, true}, std::pair{hidden, false}}) {
        files["store.hpp"] = "#include \"fn.hpp\"\n" + text;
        test::feed(g, "store.hpp", files["store.hpp"]);
        g.settle();
        EXPECT_EQ(has_edge(g, edge), resolved) << test::reference_edges(g);
        expect_fresh(g, files);
    }
}

TEST(ResolveIncludes, ABodyEditInAHeaderReResolvesNothing) {
    CodeGraph g;
    test::load(g, project("using namespace lib;\ninline int size() { return 1; }\n"));
    const auto before = g.resolver().stats().files_resolved;
    test::feed(g, "use.hpp", "using namespace lib;\ninline int size() { return 1 + 1; }\n");
    g.settle();
    EXPECT_EQ(g.resolver().stats().files_resolved, before);
}

TEST(ResolveIncludes, AClosureOverBudgetGivesCandidates) {
    constexpr std::size_t over = 2048;
    const auto build = [](std::size_t headers) {
        Files files{{"lib.hpp", "#pragma once\nnamespace lib { void f(); }\n"
                                "using namespace lib;\n"}};
        std::string all = "#include \"lib.hpp\"\n";
        for (std::size_t i = 0; i < headers; ++i) {
            const auto name = "h" + std::to_string(i) + ".hpp";
            files[name] = "#pragma once\n";
            all += "#include \"" + name + "\"\n";
        }
        files["main.cpp"] = all + "void run() { f(); }\n";
        return files;
    };
    CodeGraph within;
    test::load(within, build(8));
    EXPECT_TRUE(has_edge(within, kCallsLib)) << test::reference_edges(within);
    CodeGraph past;
    test::load(past, build(over));
    EXPECT_FALSE(has_edge(past, kCallsLib));
    EXPECT_TRUE(has_edge(past, "main.cpp:run -calls_candidate[heuristic of 1]-> lib.hpp:lib::f"));
}

/// The node kind of impl.cpp's out-of-line `outer::client::notify`.
graph::NodeKind notify_kind(const CodeGraph& g) {
    return g.sink().node(g.node("impl.cpp", "outer::client::notify").value()).kind;
}

const std::string kNotify =
    "#include \"client.hpp\"\n"
    "void outer::client::notify() {}\nvoid run() { outer::client::notify(); }\n";

TEST(ResolveIncludes, AnOutOfLineDefinitionInANamespaceTakesItsOwnersKind) {
    const std::string source = "namespace outer { namespace client { void notify(); }\n"
                               "void client::notify() {} }\n"
                               "namespace other { class client { void notify(); };\n"
                               "void client::notify() {} }\n";
    CodeGraph g;
    test::load(g, {{"impl.cpp", source}});
    std::vector<graph::NodeKind> kinds;
    const auto facts = test::extract("cpp", source);
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (extract::cpp_out_of_line(facts.defs, d)) {
            kinds.push_back(g.sink().node(g.materializer().node({0, d})).kind);
        }
    }
    EXPECT_EQ(kinds, (std::vector{graph::NodeKind::function, graph::NodeKind::method}));
}

TEST(ResolveIncludes, AnOutOfLineDefinitionTakesItsOwnersKind) {
    const std::string space = "namespace outer { namespace client { void notify(); } }\n";
    const std::string cls = "namespace outer { class client { static void notify(); }; }\n";
    CodeGraph g;
    Files files{{"impl.cpp", kNotify}};
    test::load(g, files);
    EXPECT_EQ(notify_kind(g), graph::NodeKind::method) << "nothing says what client is";
    for (const auto& [header, kind] :
         {std::pair{space, graph::NodeKind::function}, std::pair{cls, graph::NodeKind::method},
          std::pair{space, graph::NodeKind::function}}) {
        files["client.hpp"] = header;
        test::feed(g, "client.hpp", header);
        g.settle();
        EXPECT_EQ(notify_kind(g), kind);
        expect_fresh(g, files);
    }
    g.remove("client.hpp");
    g.settle();
    EXPECT_EQ(notify_kind(g), graph::NodeKind::method);
}

// A corrected node is a new one, and the old one is gone (ADR 0009).
TEST(ResolveIncludes, ANodeWhoseKindIsSettledLaterIsReplaced) {
    CodeGraph g;
    test::load(g, {{"impl.cpp", kNotify}});
    const auto before = g.node("impl.cpp", "outer::client::notify").value();
    test::feed(g, "client.hpp", "namespace outer { namespace client { void notify(); } }\n");
    g.settle();
    const auto after = g.node("impl.cpp", "outer::client::notify").value();
    EXPECT_NE(after, before);
    EXPECT_THROW((void)g.sink().node(before), ulsp::core::InvariantError);
    EXPECT_TRUE(g.sink().incident_edges(after).size() > 1) << "contained, and called";
}

TEST(ResolveIncludes, AnOwnerNothingNamesIsForgotten) {
    const auto facts = test::extract("cpp", "void client::notify() {}\n");
    graph::OwnerKinds owners;
    owners.replace(0, &facts);
    EXPECT_EQ(owners.take_touched().size(), 1U);
    EXPECT_EQ(owners.size(), 1U);
    owners.replace(0, nullptr);
    EXPECT_TRUE(owners.take_touched().empty());
    EXPECT_EQ(owners.size(), 0U);
}

TEST(ResolveIncludes, ARestoredOutOfLineDefinitionKeepsItsOwnersKind) {
    CodeGraph g;
    const Files files{{"client.hpp", "namespace outer { namespace client { void notify(); } }\n"},
                      {"impl.cpp", kNotify}};
    test::load(g, files);
    ASSERT_EQ(notify_kind(g), graph::NodeKind::function);

    CodeGraph warm;
    warm.begin_restore(g.sink().node_end(), files.size());
    for (const std::string path : {"impl.cpp", "client.hpp"}) { // the owner comes last
        const auto id = g.resolver().find(path).value();
        const auto facts =
            std::make_shared<const extract::FileFacts>(test::extract("cpp", files.at(path)));
        std::vector<graph::GraphId> defs;
        for (std::uint32_t d = 0; d < facts->defs.size(); ++d) {
            defs.push_back(g.materializer().node({id, d}));
        }
        auto resolution = g.resolver().resolution(id);
        for (auto& e : resolution.edges) { // ids follow restore order
            e.to.file = g.resolver().path(e.to.file) == "impl.cpp" ? 0 : 1;
        }
        for (auto& imp : resolution.imports) {
            for (auto& target : imp.targets) {
                target = g.resolver().path(target) == "impl.cpp" ? 0 : 1;
            }
        }
        warm.restore(path, resolve::in_memory(facts), std::move(resolution),
                     g.materializer().node({id, extract::kNone}), defs);
    }
    warm.restore_edges(0);
    warm.restore_edges(1);
    warm.finish_restore();
    EXPECT_EQ(notify_kind(warm), graph::NodeKind::function);
    EXPECT_EQ(test::reference_edges(warm), test::reference_edges(g));
}

} // namespace
