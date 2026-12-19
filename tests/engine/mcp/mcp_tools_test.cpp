// Golden answers per tool on the polyglot fixture (TypeScript, Python, Go,
// Markdown), through a real McpServer. Regenerate: ULSP_UPDATE_GOLDEN=1
// bin/dev test engine_mcp_tools; review the diff.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::McpFixture;

class EngineMcpTools : public McpFixture {
protected:
    void SetUp() override { start(); }

    void golden(const std::string& file, const std::string& tool, const std::string& args) {
        const auto r = call(tool, args);
        EXPECT_FALSE(r.is_error) << r.text;
        expect_golden(file, r.text);
    }
};

TEST_F(EngineMcpTools, ExploreByNames) {
    golden("explore/names.txt", "explore", R"({"query":"parseConfig open_store"})");
}

TEST_F(EngineMcpTools, ExploreByQuestion) {
    golden("explore/question.txt", "explore",
           R"({"query":"how does the service open the store and what calls serve?"})");
}

TEST_F(EngineMcpTools, ExploreByPathAndQualifiedName) {
    golden("explore/path.txt", "explore", R"({"query":"src/log.ts Store.get"})");
}

TEST_F(EngineMcpTools, ExploreWithNoMatchOffersGuidanceNotAnError) {
    golden("explore/not_found.txt", "explore", R"({"query":"zzqqxx"})");
}

TEST_F(EngineMcpTools, Search) {
    golden("tools/search.txt", "search", R"({"query":"config"})");
}

TEST_F(EngineMcpTools, SearchPagesWithACursor) {
    golden("tools/search_page2.txt", "search", R"({"query":"config","limit":2,"cursor":"p2"})");
}

TEST_F(EngineMcpTools, Symbol) {
    golden("tools/symbol.txt", "symbol", R"({"handle":"parseConfig"})");
}

TEST_F(EngineMcpTools, SymbolFileOutline) {
    golden("tools/symbol_outline.txt", "symbol", R"({"file":"src/config.ts"})");
}

TEST_F(EngineMcpTools, RelationsCallersTwoHops) {
    golden("tools/relations_callers.txt", "relations",
           R"({"handle":"open_store","direction":"callers","depth":2})");
}

TEST_F(EngineMcpTools, RelationsCallees) {
    golden("tools/relations_callees.txt", "relations",
           R"({"handle":"main","direction":"callees","depth":1})");
}

TEST_F(EngineMcpTools, CallersAreCallEdgesNotTypeUsers) {
    // parseConfig and defaults name the Config interface; neither calls it.
    const auto r = call("relations", R"({"handle":"Config","direction":"callers"})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("summary: 0 callers"), std::string::npos) << r.text;
    const auto sym = call("symbol", R"({"handle":"Config","include_code":false})");
    EXPECT_NE(sym.text.find("callers: 0, callees: 0, other relations: "), std::string::npos)
        << sym.text;
}

TEST_F(EngineMcpTools, PathRefusesUncertainEdgesUnlessAllowed) {
    const auto r = call("path", R"({"from":"restart","to":"defaults","allow_heuristic":true})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("summary: 3 hops from restart to defaults\n"), std::string::npos)
        << r.text;
    const auto bad = call("path", R"({"from":"restart","to":"defaults","allow_heuristic":"yes"})");
    EXPECT_TRUE(bad.is_error) << bad.text;
}

// ADR 0010 (#152): impact and relations walk certain edges, count the
// guesses, and follow them only on request. `x.fetch()` on an untyped
// receiver is a candidate call to both fetch methods, never a caller.
TEST_F(EngineMcpTools, ImpactAndRelationsFollowGuessesOnlyOnRequest) {
    write_file("pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                 "class Beta:\n    def fetch(self):\n        return 2\n\n\n"
                                 "def guess(x):\n    return x.fetch()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);

    const auto callers = call("relations", R"({"handle":"Alpha.fetch"})");
    EXPECT_FALSE(callers.is_error) << callers.text;
    EXPECT_NE(callers.text.find("summary: 0 callers within 1 hop (0 certain, 0 uncertain; "
                                "+1 uncertain not followed)"),
              std::string::npos)
        << callers.text;
    EXPECT_NE(callers.text.find("\"allow_heuristic\":true"), std::string::npos) << callers.text;
    const auto all = call("relations", R"({"handle":"Alpha.fetch","allow_heuristic":true})");
    EXPECT_NE(all.text.find("summary: 1 callers within 1 hop (0 certain, 1 uncertain)"),
              std::string::npos)
        << all.text;
    EXPECT_NE(all.text.find("function guess"), std::string::npos) << all.text;

    const auto impact = call("impact", R"({"handles":["Alpha.fetch"]})");
    EXPECT_NE(impact.text.find("dependents (0 certain, +1 uncertain not followed; depth ≤ 3)"),
              std::string::npos)
        << impact.text;
    EXPECT_EQ(impact.text.find("function guess"), std::string::npos) << impact.text;
    const auto wide = call("impact", R"({"handles":["Alpha.fetch"],"allow_heuristic":true})");
    EXPECT_NE(wide.text.find("dependents (0 certain, 1 uncertain; depth ≤ 3)"), std::string::npos)
        << wide.text;
    EXPECT_NE(wide.text.find("function guess"), std::string::npos) << wide.text;
    EXPECT_TRUE(call("impact", R"({"handles":["Alpha.fetch"],"allow_heuristic":1})").is_error);
}

// A route is found by its path, reaches its handler, and is where the impact of
// what the handler calls ends.
TEST_F(EngineMcpTools, ARouteIsFoundAndEndsAnImpact) {
    write_file("src/web.ts", "import { loadOne } from './web_store';\n"
                             "export function showOne(req: unknown) { return loadOne(); }\n"
                             "app.get('/accounts/:id', showOne);\n");
    write_file("src/web_store.ts", "export function loadOne() { return 1; }\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    for (const std::string query : {"/accounts/:id", "GET /accounts/:id"}) {
        const auto found = call("search", R"({"query":")" + query + R"("})");
        EXPECT_NE(found.text.find("GET /accounts/:id"), std::string::npos) << found.text;
    }
    const auto callers = call("relations", R"({"handle":"showOne","direction":"callers"})");
    EXPECT_NE(callers.text.find("GET /accounts/:id"), std::string::npos) << callers.text;
    EXPECT_NE(callers.text.find("(1 certain, 0 uncertain)"), std::string::npos) << callers.text;
    const auto impact = call("impact", R"({"handles":["loadOne"]})");
    EXPECT_NE(impact.text.find("GET /accounts/:id"), std::string::npos) << impact.text;
    const auto path = call("path", R"({"from":"GET /accounts/:id","to":"loadOne"})");
    EXPECT_NE(path.text.find("2 hops from GET /accounts/:id to loadOne"), std::string::npos)
        << path.text;
    const auto renamed = call("rename", R"({"handle":"GET /accounts/:id","new_name":"x"})");
    EXPECT_NE(renamed.text.find("status: refused"), std::string::npos) << renamed.text;
}

TEST_F(EngineMcpTools, RelationsImporters) {
    golden("tools/relations_importers.txt", "relations",
           R"({"handle":"parseConfig","direction":"importers"})");
}

TEST_F(EngineMcpTools, ImpactOfHandles) {
    golden("tools/impact_handles.txt", "impact", R"({"handles":["#698d88"],"depth":5})");
}

TEST_F(EngineMcpTools, ImpactOfADiff) {
    golden("tools/impact_diff.txt", "impact",
           R"({"diff":"--- a/src/config.ts\n+++ b/src/config.ts\n@@ -7,1 +7,1 @@\n-x\n+y\n"})");
}

TEST_F(EngineMcpTools, ImpactOfFileRanges) {
    golden("tools/impact_ranges.txt", "impact", R"({"files_ranges":["src/log.ts:3-5"]})");
}

TEST_F(EngineMcpTools, Path) {
    golden("tools/path.txt", "path", R"({"from":"restart","to":"defaults"})");
}

TEST_F(EngineMcpTools, MapRepoMap) {
    golden("tools/map_repo.txt", "map", R"({})");
}

TEST_F(EngineMcpTools, MapRepoMapFocused) {
    golden("tools/map_focus.txt", "map", R"({"focus":["pkg/service.py"],"budget_chars":2000})");
}

// An edit tombstones the file's old rows; the map ranks live rows only (it
// asked a dead row for its handle and answered "row N is not a live row").
TEST_F(EngineMcpTools, MapRepoMapAfterAnEdit) {
    const auto without_epoch = [](std::string text) {
        const auto at = text.find("index: epoch ");
        return at == std::string::npos ? text : text.erase(at, text.find('\n', at) - at);
    };
    const auto before = call("map", R"({})");
    ASSERT_FALSE(before.is_error) << before.text;
    write_file("src/config.ts", ulsp::test::slurp(repo() / "src/config.ts") + "\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto after = call("map", R"({})");
    EXPECT_FALSE(after.is_error) << after.text;
    EXPECT_EQ(without_epoch(after.text), without_epoch(before.text));
}

TEST_F(EngineMcpTools, MapArchitecture) {
    golden("tools/map_architecture.txt", "map", R"({"mode":"architecture"})");
}

TEST_F(EngineMcpTools, MapFileTree) {
    golden("tools/map_file_tree.txt", "map", R"({"mode":"file_tree"})");
}

TEST_F(EngineMcpTools, StructuralSearch) {
    golden("tools/structural_ts.txt", "structural_search",
           R"j({"pattern":"parseConfig($X)","lang":"typescript"})j");
}

TEST_F(EngineMcpTools, StructuralSearchPython) {
    golden("tools/structural_py.txt", "structural_search",
           R"j({"pattern":"$S.get($$$)","lang":"python"})j");
}

TEST_F(EngineMcpTools, StructuralSearchWithRules) {
    golden("tools/structural_rules.txt", "structural_search",
           R"j({"pattern":"parseConfig($X)","lang":"typescript",)j"
           R"j("rules":{"inside":"function main(): void { $$$ }","not":{"has":"defaults()"}}})j");
    const auto none =
        call("structural_search", R"j({"pattern":"parseConfig($X)","lang":"typescript",)j"
                                  R"j("rules":{"not":{"inside":"function main(): void { $$$ }"},)j"
                                  R"j("has":"defaults()"}})j");
    EXPECT_FALSE(none.is_error) << none.text;
    EXPECT_NE(none.text.find("summary: 0 matches in 0 of 4 typescript files"), std::string::npos)
        << none.text;
    EXPECT_NE(none.text.find("rules: has `defaults()`; not inside `function main(): void { $$$ }`"),
              std::string::npos)
        << none.text;
}

TEST_F(EngineMcpTools, StructuralSearchRefusesMalformedRules) {
    const std::string base = R"j({"pattern":"parseConfig($X)","lang":"typescript","rules":)j";
    for (const auto& [rules, problem] : std::vector<std::pair<std::string, std::string>>{
             {R"j("inside")j", "'rules' must be an object"},
             {R"j({})j", "'rules' names no rule"},
             {R"j({"not":{}})j", "'rules' names no rule"},
             {R"j({"outside":"f()"})j", "unknown argument 'outside'"},
             {R"j({"not":{"projectPath":"x"}})j", "unknown argument 'projectPath'"},
             {R"j({"has":"f((("})j", "rule `has`"},
         }) {
        const auto r = call("structural_search", base + rules + "}");
        EXPECT_TRUE(r.is_error) << rules << "\n" << r.text;
        EXPECT_NE(r.text.find(problem), std::string::npos) << rules << "\n" << r.text;
    }
}

TEST_F(EngineMcpTools, PathListsAlternativesBestFirst) {
    write_file("pkg/kpaths.py", "def kp_target():\n    return 1\n\n\n"
                                "def kp_short():\n    return kp_target()\n\n\n"
                                "def kp_long():\n    return kp_short()\n\n\n"
                                "def kp_top():\n    kp_short()\n    return kp_long()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    golden("tools/path_k.txt", "path", R"({"from":"kp_top","to":"kp_target","k":3})");

    // max_hops bounds every route; k = 1 keeps its layout.
    const auto capped = call("path", R"({"from":"kp_top","to":"kp_target","k":2,"max_hops":2})");
    EXPECT_NE(capped.text.find("summary: 1 path from kp_top to kp_target (2 hops); "
                               "no other path within 2 hops\n"),
              std::string::npos)
        << capped.text;
    const auto none = call("path", R"({"from":"kp_top","to":"kp_target","k":2,"max_hops":1})");
    EXPECT_NE(none.text.find("status: not_found\n"
                             "summary: the shortest path is 2 hops, over max_hops 1\n"),
              std::string::npos)
        << none.text;
    const auto one = call("path", R"({"from":"kp_top","to":"kp_target"})");
    EXPECT_NE(one.text.find("summary: 2 hops from kp_top to kp_target\n"), std::string::npos)
        << one.text;
    EXPECT_EQ(one.text.find("path 1:"), std::string::npos) << one.text;
    EXPECT_TRUE(call("path", R"({"from":"kp_top","to":"kp_target","k":6})").is_error);
}

// "The shortest path" is counted in hops: with guesses allowed the answer
// prefers the three-hop certain route, but the shortest is the two-hop guess
// (PR #288 review). And a guessed route that fits is shown, also for k = 1.
TEST_F(EngineMcpTools, PathNamesTheShortestRouteInHopsWhenNoneFits) {
    write_file("pkg/kq.py", "class KqAlpha:\n    def kq_fetch(self):\n        return 1\n\n\n"
                            "class KqBeta:\n    def kq_fetch(self):\n        return 2\n\n\n"
                            "def kq_sure():\n    return kq_helper()\n\n\n"
                            "def kq_helper():\n    return (KqAlpha() or None).kq_fetch()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const std::string ends = R"("from":"kq_sure","to":"KqAlpha.kq_fetch","allow_heuristic":true)";
    for (const std::string k : {"1", "2"}) {
        const auto none = call("path", "{" + ends + R"(,"max_hops":1,"k":)" + k + "}");
        EXPECT_NE(none.text.find("status: not_found\n"
                                 "summary: the shortest path is 2 hops, over max_hops 1\n"),
                  std::string::npos)
            << k << "\n"
            << none.text;
    }
    const auto certain = call("path", "{" + ends + "}");
    EXPECT_NE(certain.text.find("summary: 3 hops from kq_sure to KqAlpha.kq_fetch\n"),
              std::string::npos)
        << certain.text;
    const auto fits = call("path", "{" + ends + R"(,"max_hops":2})");
    EXPECT_NE(fits.text.find("summary: 2 hops from kq_sure to KqAlpha.kq_fetch "
                             "(1 over uncertain edges)\n"),
              std::string::npos)
        << fits.text;
    const auto two = call("path", "{" + ends + R"(,"max_hops":2,"k":2})");
    EXPECT_NE(two.text.find("; the route with the fewest uncertain hops is 3 hops, "
                            "over max_hops 2"),
              std::string::npos)
        << two.text;
}

TEST_F(EngineMcpTools, StatusReportsTheIndex) {
    const auto r = call("status");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("files_done: 10\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("  failed: 0\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("  python: "), std::string::npos) << r.text;
    EXPECT_NE(r.text.find(" 0 failed, level T2\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("index: epoch "), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("watch: injected"), std::string::npos) << r.text;
}

TEST_F(EngineMcpTools, SettleSeesAnOutOfEditorWrite) {
    write_file("src/log.ts",
               ulsp::test::slurp(repo() / "src/log.ts") + "export function extra( {\n");
    const auto r = call("settle", R"({"timeout_ms":8000})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("changed: src/log.ts\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("parse errors: src/log.ts\n"), std::string::npos) << r.text;
    const auto again = call("settle", R"({"epoch":0})");
    EXPECT_NE(again.text.find("summary: already at epoch"), std::string::npos) << again.text;
}

TEST_F(EngineMcpTools, NotFoundSymbolOffersNearestMatches) {
    const auto r = call("symbol", R"({"handle":"parseConfg"})");
    EXPECT_FALSE(r.is_error);
    EXPECT_NE(r.text.find("status: not_found"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("parseConfig"), std::string::npos) << r.text;
}

TEST_F(EngineMcpTools, SymbolSourceIsDedupedWithinASession) {
    const auto first = call("symbol", R"({"handle":"open_store"})");
    EXPECT_NE(first.text.find("6\tdef open_store():"), std::string::npos) << first.text;
    const auto second = call("symbol", R"({"handle":"open_store"})");
    EXPECT_EQ(second.text.find("6\tdef open_store():"), std::string::npos) << second.text;
    EXPECT_NE(second.text.find("source sent earlier"), std::string::npos) << second.text;
    const auto third = call("symbol", R"({"handle":"open_store","dedup":false})");
    EXPECT_NE(third.text.find("6\tdef open_store():"), std::string::npos) << third.text;
}

TEST_F(EngineMcpTools, ExploreDoesNotDedupByDefault) {
    const auto a = call("explore", R"({"query":"open_store"})");
    const auto b = call("explore", R"({"query":"open_store"})");
    EXPECT_EQ(a.text, b.text);
}

} // namespace
