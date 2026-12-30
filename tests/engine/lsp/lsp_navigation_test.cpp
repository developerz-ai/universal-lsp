// L3–L5 and the ulsp/* extensions on the polyglot fixture: navigation,
// references, rename (and its refusal), hierarchies, workspace symbols,
// hover, signature help, completion, links and lenses — with the open
// buffer winning over the disk.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ulsp::test {
namespace {

TEST_F(LspNavigation, DefinitionCrossesFiles) {
    EXPECT_EQ(locations(request("textDocument/definition", at(main_, 4, 18))),
              (std::vector<Loc>{{"src/config.ts", 1, 16}}));
    EXPECT_EQ(locations(request("textDocument/declaration", at(main_, 4, 18))),
              (std::vector<Loc>{{"src/config.ts", 1, 16}}));
    // On the definition itself: itself.
    EXPECT_EQ(locations(request("textDocument/definition", at(main_, 3, 17))),
              (std::vector<Loc>{{"src/main.ts", 3, 16}}));
    EXPECT_TRUE(request("textDocument/definition", at(main_, 2, 0)).result().is_null());
}

TEST_F(LspNavigation, ReferencesWithAndWithoutTheDeclaration) {
    const auto refs = [&](bool declaration) {
        return locations(request("textDocument/references",
                                 R"({"textDocument":{"uri":")" + main_ + R"("},"position":)" +
                                     position(4, 18) + R"(,"context":{"includeDeclaration":)" +
                                     (declaration ? "true" : "false") + "}}"));
    };
    const std::vector<Loc> uses{{"src/main.ts", 0, 9},
                                {"src/main.ts", 4, 17},
                                {"test/config.test.ts", 0, 9},
                                {"test/config.test.ts", 4, 4}};
    EXPECT_EQ(refs(false), uses);
    std::vector<Loc> with = uses;
    with.emplace_back("src/config.ts", 1, 16);
    std::sort(with.begin(), with.end());
    EXPECT_EQ(refs(true), with);
}

TEST_F(LspNavigation, TheOpenBufferWinsOverTheDisk) {
    // Two lines pushed in front, unsaved: every position in main.ts moves.
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + main_ +
                                         R"(","version":2},"contentChanges":[{"range":{"start":)" +
                                         position(0, 0) + R"(,"end":)" + position(0, 0) +
                                         R"(},"text":"// a\n// b\n"}]})");
    EXPECT_EQ(locations(request("textDocument/definition", at(main_, 6, 18))),
              (std::vector<Loc>{{"src/config.ts", 1, 16}}));
    const auto refs =
        locations(request("textDocument/references",
                          R"({"textDocument":{"uri":")" + main_ + R"("},"position":)" +
                              position(6, 18) + R"(,"context":{"includeDeclaration":false}})"));
    EXPECT_TRUE(std::find(refs.begin(), refs.end(), Loc{"src/main.ts", 6, 17}) != refs.end());
    EXPECT_TRUE(std::find(refs.begin(), refs.end(), Loc{"src/main.ts", 2, 9}) != refs.end());
}

TEST_F(LspNavigation, RenameEditsEveryProvenSite) {
    const Reply prepared = request("textDocument/prepareRename", at(main_, 4, 18));
    EXPECT_EQ(prepared.result().require("placeholder").as_string(), "parseConfig");
    const Reply r =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + main_ + R"("},"position":)" +
                                           position(4, 18) + R"(,"newName":"loadConfig"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    std::vector<Loc> edits;
    for (const auto& file : {"src/config.ts", "src/main.ts", "test/config.test.ts"}) {
        const auto list = r.result().require("changes").require(uri(file));
        for (const auto& edit : list.elements()) {
            EXPECT_EQ(edit.require("newText").as_string(), "loadConfig");
            const auto s = edit.require("range").require("start");
            edits.emplace_back(file, s.require("line").as_uint32(),
                               s.require("character").as_uint32());
        }
    }
    std::sort(edits.begin(), edits.end());
    EXPECT_EQ(edits, (std::vector<Loc>{{"src/config.ts", 1, 16},
                                       {"src/main.ts", 0, 9},
                                       {"src/main.ts", 4, 17},
                                       {"test/config.test.ts", 0, 9},
                                       {"test/config.test.ts", 4, 4}}));
}

TEST_F(LspNavigation, RenameRefusesWhenAReferenceIsOnlyACandidate) {
    // `store.get(...)`: whoever calls serve() may give any `store`: a candidate edge.
    const auto service = uri("pkg/service.py");
    open(service, slurp(repo() / "pkg/service.py"), "python");
    const Reply from_use = request("textDocument/rename",
                                   R"({"textDocument":{"uri":")" + service + R"("},"position":)" +
                                       position(5, 18) + R"(,"newName":"fetch"})");
    EXPECT_EQ(from_use.error(), -32803);
    EXPECT_NE(from_use.message().find("candidate"), std::string::npos) << from_use.message();
    EXPECT_NE(from_use.message().find("nothing was changed"), std::string::npos);

    const auto store = uri("pkg/store.py");
    open(store, slurp(repo() / "pkg/store.py"), "python");
    const Reply from_definition =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + store + R"("},"position":)" +
                                           position(1, 9) + R"(,"newName":"fetch"})");
    EXPECT_EQ(from_definition.error(), -32803);
    EXPECT_NE(from_definition.message().find("pkg/service.py:6"), std::string::npos)
        << from_definition.message();
}

class LspRenameGuard : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin.open_store()\n");
        // Past the 32 candidates a reference may have, so that no edge records the call.
        for (int i = 0; i < 40; ++i) {
            spit(repo() / ("many/m" + std::to_string(i) + ".py"),
                 "def open_store():\n    return 1\n");
        }
        LspNavigation::SetUp();
    }

    Reply rename_open_store() {
        const auto store = uri("pkg/store.py");
        open(store, slurp(repo() / "pkg/store.py"), "python");
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + store +
                                                  R"("},"position":)" + position(5, 5) +
                                                  R"(,"newName":"make_store"})");
    }
};

// Index and text disagree: the text names it where no edge does, so an edit
// would leave that line calling nothing.
TEST_F(LspRenameGuard, RenameRefusesWhileAUseIsUnexplained) {
    const Reply r = rename_open_store();
    EXPECT_EQ(r.error(), -32803);
    EXPECT_NE(r.message().find("1 use of the name: pkg/late.py:2"), std::string::npos)
        << r.message();
    EXPECT_NE(r.message().find("nothing was changed"), std::string::npos) << r.message();
}

TEST_F(LspRenameGuard, AnOpenBufferIsReadInsteadOfTheDisk) {
    open(uri("pkg/late.py"), "def late(plugin):\n    return plugin.run()\n", "python");
    const Reply r = rename_open_store();
    EXPECT_EQ(r.error(), 0) << r.message();
}

TEST_F(LspNavigation, RenameRejectsABadName) {
    const Reply r =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + main_ + R"("},"position":)" +
                                           position(4, 18) + R"(,"newName":"9lives"})");
    EXPECT_EQ(r.error(), -32602);
}

TEST_F(LspNavigation, CallHierarchyBothWays) {
    const Reply prepared = request("textDocument/prepareCallHierarchy", at(main_, 3, 17));
    ASSERT_EQ(prepared.result().elements().size(), 1U);
    rpc::MutDoc d;
    const std::string item = d.write(d.copy(prepared.result().elements()[0]));
    std::set<std::string> callees;
    for (const auto& call :
         request("callHierarchy/outgoingCalls", R"({"item":)" + item + "}").result().elements()) {
        callees.emplace(call.require("to").require("name").as_string());
        EXPECT_FALSE(call.require("fromRanges").elements().empty());
    }
    EXPECT_EQ(callees, (std::set<std::string>{"log", "parseConfig"}));

    const auto config = uri("src/config.ts");
    const Reply callee = request("textDocument/prepareCallHierarchy", at(config, 1, 18));
    const std::string parse_item = d.write(d.copy(callee.result().elements()[0]));
    std::set<std::string> callers;
    for (const auto& call : request("callHierarchy/incomingCalls", R"({"item":)" + parse_item + "}")
                                .result()
                                .elements()) {
        callers.emplace(call.require("from").require("name").as_string());
    }
    EXPECT_TRUE(callers.contains("main"));
}

TEST_F(LspNavigation, TypeHierarchyAndImplementation) {
    const auto shapes = uri("src/shapes.ts");
    open(shapes, slurp(repo() / "src/shapes.ts"), "typescript");
    const Reply prepared = request("textDocument/prepareTypeHierarchy", at(shapes, 4, 14));
    ASSERT_EQ(prepared.result().elements().size(), 1U);
    rpc::MutDoc d;
    const std::string square = d.write(d.copy(prepared.result().elements()[0]));
    std::set<std::string> supers;
    for (const auto& t :
         request("typeHierarchy/supertypes", R"({"item":)" + square + "}").result().elements()) {
        supers.emplace(t.require("name").as_string());
    }
    EXPECT_TRUE(supers.contains("Base"));

    const Reply base = request("textDocument/prepareTypeHierarchy", at(shapes, 3, 14));
    const std::string base_item = d.write(d.copy(base.result().elements()[0]));
    std::set<std::string> subs;
    for (const auto& t :
         request("typeHierarchy/subtypes", R"({"item":)" + base_item + "}").result().elements()) {
        subs.emplace(t.require("name").as_string());
    }
    EXPECT_EQ(subs, (std::set<std::string>{"Square"}));
    EXPECT_EQ(locations(request("textDocument/implementation", at(shapes, 3, 14))),
              (std::vector<Loc>{{"src/shapes.ts", 4, 13}}));
}

TEST_F(LspNavigation, WorkspaceSymbolsRankTheMatch) {
    const Reply r = request("workspace/symbol", R"({"query":"parseConf"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    ASSERT_TRUE(r.result().is_array()) << dump(r);
    const auto hits = r.result().elements();
    ASSERT_FALSE(hits.empty());
    EXPECT_EQ(hits[0].require("name").as_string(), "parseConfig");
    EXPECT_EQ(hits[0].require("kind").as_int(), 12);
    EXPECT_EQ(std::get<0>(loc(hits[0].require("location").require("uri"),
                              hits[0].require("location").require("range"))),
              "src/config.ts");
}

TEST_F(LspNavigation, HoverShowsTheSignatureAndDocComment) {
    const auto value = std::string(request("textDocument/hover", at(main_, 4, 18))
                                       .result()
                                       .require("contents")
                                       .require("value")
                                       .as_string());
    EXPECT_EQ(value, "```typescript\nfunction parseConfig(path: string): Config\n```\n\n"
                     "Parses the configuration file at `path`.");
}

TEST_F(LspNavigation, SignatureHelpCountsArguments) {
    const Reply r = request("textDocument/signatureHelp", at(main_, 4, 30));
    const auto signature = r.result().require("signatures").elements().at(0);
    EXPECT_EQ(signature.require("label").as_string(), "function parseConfig(path: string): Config");
    EXPECT_EQ(signature.require("parameters").elements().at(0).require("label").as_string(),
              "path: string");
    EXPECT_EQ(r.result().require("activeParameter").as_int(), 0);
}

TEST_F(LspNavigation, CompletionOffersVisibleNamesAndKeywords) {
    const auto labels = [&](std::uint32_t line, std::uint32_t character) {
        std::set<std::string> out;
        for (const auto& item : request("textDocument/completion", at(main_, line, character))
                                    .result()
                                    .require("items")
                                    .elements()) {
            out.emplace(item.require("label").as_string());
        }
        return out;
    };
    EXPECT_TRUE(labels(5, 4).contains("log")); // `lo|g(...)`: an imported name
    EXPECT_TRUE(
        labels(4, 3).contains("const")); // `  c|onst config`: a keyword, at a statement's start
    // `  const c|onfig`: only a name may follow `const` (lsp_keyword_lookahead_test.cpp).
    EXPECT_FALSE(labels(4, 9).contains("const"));
}

TEST_F(LspNavigation, LinksAndLenses) {
    std::vector<std::string> targets;
    for (const auto& link :
         request("textDocument/documentLink", R"({"textDocument":{"uri":")" + main_ + R"("}})")
             .result()
             .elements()) {
        targets.push_back(relative(link.require("target").as_string()));
    }
    EXPECT_EQ(targets, (std::vector<std::string>{"src/config.ts", "src/log.ts"}));
    std::map<std::uint32_t, std::string> titles;
    for (const auto& lens : request("textDocument/codeLens",
                                    R"({"textDocument":{"uri":")" + uri("src/config.ts") + R"("}})")
                                .result()
                                .elements()) {
        titles[lens.require("range").require("start").require("line").as_uint32()] =
            lens.require("command").require("title").as_string();
    }
    EXPECT_EQ(titles[1], "4 references"); // parseConfig: main.ts and the test, import + call each
    EXPECT_EQ(titles[5], "1 reference");
}

// ADR 0010 (#152): `store.get(...)` in serve() is a guess; ulsp/impact
// counts it and follows it only with allowHeuristic.
TEST_F(LspNavigation, ImpactFollowsGuessesOnlyWithAllowHeuristic) {
    const auto names = [](const Reply& r) {
        std::set<std::string> out;
        for (const auto& item : r.result().require("items").elements()) {
            out.emplace(item.require("name").as_string());
        }
        return out;
    };
    const Reply certain = request("ulsp/impact", R"({"symbol":"Store.get"})");
    ASSERT_EQ(certain.error(), 0) << certain.message();
    EXPECT_FALSE(names(certain).contains("serve")) << dump(certain);
    EXPECT_EQ(certain.result().require("uncertain").as_uint32(), 1U) << dump(certain);

    const Reply wide = request("ulsp/impact", R"({"symbol":"Store.get","allowHeuristic":true})");
    ASSERT_EQ(wide.error(), 0) << wide.message();
    EXPECT_TRUE(names(wide).contains("serve")) << dump(wide);
    EXPECT_EQ(wide.result().require("uncertain").as_uint32(), 0U);
    for (const auto& item : wide.result().require("items").elements()) {
        EXPECT_TRUE(item.require("heuristic").as_bool()) << dump(wide);
    }
}

TEST_F(LspNavigation, ImpactOfADiffNamesTheFilesItDoesNotKnow) {
    const Reply r = request(
        "ulsp/impact", R"({"diff":"--- a/no/such.ts\n+++ b/no/such.ts\n@@ -1 +1 @@\n-x\n+y\n"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    ASSERT_EQ(r.result().require("notIndexed").elements().size(), 1U);
    EXPECT_EQ(r.result().require("notIndexed").elements()[0].as_string(), "no/such.ts");
}

TEST_F(LspNavigation, ExtensionsAnswerLikeTheMcpTools) {
    // This request shares didOpen's document lane. The workspace extensions
    // have their own lane and can otherwise observe the state before didOpen.
    const Reply opened =
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + main_ + R"("}})");
    ASSERT_EQ(opened.error(), 0) << opened.message();

    const Reply impact = request("ulsp/impact", at(main_, 4, 18));
    ASSERT_EQ(impact.error(), 0) << impact.message();
    std::set<std::string> names;
    for (const auto& item : impact.result().require("items").elements()) {
        names.emplace(item.require("name").as_string());
    }
    EXPECT_TRUE(names.contains("main"));
    EXPECT_FALSE(impact.result().require("tests").elements().empty());

    const Reply explore = request("ulsp/explore", R"({"query":"parseConfig"})");
    ASSERT_EQ(explore.error(), 0) << explore.message();
    EXPECT_NE(std::string(explore.result().require("text").as_string()).find("parseConfig"),
              std::string::npos);

    const Reply status = request("ulsp/status", "{}");
    const auto folder = status.result().require("folders").elements().at(0);
    EXPECT_EQ(folder.require("state").as_string(), "ready");
    EXPECT_GT(folder.require("symbols").as_int(), 0);
    EXPECT_EQ(status.result().require("documents").elements().size(), 1U);
}

// Issue #137: the same-name fallback bound a Python name to YAML keys, TOML
// keys and Markdown headings (YAML stands for every config language here).
// Only a language that can define what the source references may answer:
// Python here, never config or prose.
class LspPolyglotNames : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/views.py", "def render():\n"
                                      "    return title() + subtitle()\n");
        spit(repo() / "pkg/titles.py", "def title():\n"
                                       "    return 't'\n");
        spit(repo() / "config.yml", "title: a\nsubtitle: b\n");
        spit(repo() / "docs/guide.md", "# title\n\n# subtitle\n");
        LspNavigation::SetUp();
        views_ = uri("pkg/views.py");
        open(views_, slurp(repo() / "pkg/views.py"), "python");
    }

    std::string views_;
};

TEST_F(LspPolyglotNames, DefinitionBindsOnlyToTheSourceLanguage) {
    // `title`: a Python definition exists — it alone answers.
    EXPECT_EQ(locations(request("textDocument/definition", at(views_, 1, 12))),
              (std::vector<Loc>{{"pkg/titles.py", 0, 4}}));
    // `subtitle`: only config keys and a heading carry the name — no answer.
    const Reply none = request("textDocument/definition", at(views_, 1, 24));
    EXPECT_TRUE(none.result().is_null() || none.result().elements().empty()) << dump(none);
}

TEST_F(LspPolyglotNames, ReferencesAndHoverShareTheLanguageBoundary) {
    const Reply refs = request("textDocument/references",
                               R"({"textDocument":{"uri":")" + views_ + R"("},"position":)" +
                                   position(1, 24) + R"(,"context":{"includeDeclaration":true}})");
    for (const Loc& l : locations(refs)) {
        EXPECT_TRUE(std::get<0>(l).ends_with(".py")) << std::get<0>(l);
    }
    const Reply hover = request("textDocument/hover", at(views_, 1, 24));
    EXPECT_TRUE(hover.result().is_null()) << dump(hover);
}

class LspTypeTargets : public LspNavigation {
protected:
    void SetUp() override {
        // The desired class sorts after enough same-name classes to fill the cap.
        for (int i = 0; i < 50; ++i) {
            const std::string suffix = std::to_string(i);
            spit(repo() / ("src/decoy" + suffix + ".ts"),
                 "namespace decoy" + suffix + " { export class Widget {} }\n");
        }
        spit(repo() / "src/qualified.ts", "namespace wanted { export class Widget {} }\n");
        spit(repo() / "src/jump.ts", "function test(value: wanted.Widget) { return value; }\n");
        spit(repo() / "jvm/PlainType.kt", "class PlainType\n");
        spit(repo() / "jvm/Source.java",
             "class Source { void use(PlainType value) { value.toString(); } }\n");
        spit(repo() / "src/alias.ts",
             "import Alias = wanted;\nfunction test(value: Alias.Widget) { return value; }\n");
        spit(repo() / "src/widget.ts", "export class Widget {}\n");
        spit(repo() / "src/module-type.ts", "import * as pkg from './widget.js';\nfunction "
                                            "test(value: pkg.Widget) { return value; }\n");
        spit(repo() / "src/barrel.ts", "export { Widget } from './widget.js';\n");
        spit(repo() / "src/barrel-type.ts", "import * as pkg from './barrel';\n"
                                            "function test(value: pkg.Widget) { return value; }\n");
        spit(repo() / "src/named.ts", "export class Widget {}\n"
                                      "export namespace Outer { export class Widget {} }\n");
        spit(repo() / "src/named-type.ts",
             "import { Outer as Renamed } from './named';\n"
             "function test(value: Renamed.Widget) { return value; }\n");
        spit(repo() / "src/scoped-alias.ts",
             "namespace First { export class Widget {} }\n"
             "namespace Second { export class Widget {} }\n"
             "namespace A { import Alias = First; function test(a: Alias.Widget) { return a; } }\n"
             "namespace B { import Alias = Second; function test(value: Alias.Widget) { return "
             "value; } }\n");
        for (int i = 0; i < 50; ++i) {
            spit(repo() / ("jvm/decoy" + std::to_string(i) + "/Widget.java"), "class Widget {}\n");
        }
        spit(repo() / "jvm/sampletypes/Widget.kt", "package sampletypes\nclass Widget\n");
        spit(repo() / "jvm/Imported.java", "import sampletypes.Widget;\nclass Imported { void "
                                           "use(Widget value) { value.toString(); } }\n"
                                           "class Other { static class Widget {} }\n");
        spit(repo() / "jvm/Member.java", "import sampletypes.Widget;\n"
                                         "class Member { static class Widget {}\n"
                                         "void use(Widget value) { value.toString(); } }\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspTypeTargets, QualifiedTypeMatchesBeforeApplyingTheResultCap) {
    const auto source = uri("src/jump.ts");
    open(source, slurp(repo() / "src/jump.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 0, 46))),
              (std::vector<Loc>{{"src/qualified.ts", 0, 32}}));
}

TEST_F(LspTypeTargets, JavaBindingsMayNameKotlinTypes) {
    const auto source = uri("jvm/Source.java");
    open(source, slurp(repo() / "jvm/Source.java"), "java");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 0, 44))),
              (std::vector<Loc>{{"jvm/PlainType.kt", 0, 6}}));
}

TEST_F(LspTypeTargets, ResolvesATypeThroughALocalNamespaceAlias) {
    const auto source = uri("src/alias.ts");
    open(source, slurp(repo() / "src/alias.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 1, 47))),
              (std::vector<Loc>{{"src/qualified.ts", 0, 32}}));
}

TEST_F(LspTypeTargets, ResolvesATypeThroughAnImportedModuleAlias) {
    const auto source = uri("src/module-type.ts");
    open(source, slurp(repo() / "src/module-type.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 1, 45))),
              (std::vector<Loc>{{"src/widget.ts", 0, 13}}));
}

TEST_F(LspTypeTargets, ImportedModuleFollowsNamedReexports) {
    const auto source = uri("src/barrel-type.ts");
    open(source, slurp(repo() / "src/barrel-type.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 1, 45))),
              (std::vector<Loc>{{"src/widget.ts", 0, 13}}));
}

TEST_F(LspTypeTargets, NamedModuleBindingRetainsItsOriginalQualifiedName) {
    const auto source = uri("src/named-type.ts");
    open(source, slurp(repo() / "src/named-type.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 1, 48))),
              (std::vector<Loc>{{"src/named.ts", 1, 38}}));
}

TEST_F(LspTypeTargets, NamespaceAliasUsesTheNearestVisibleBinding) {
    const auto source = uri("src/scoped-alias.ts");
    open(source, slurp(repo() / "src/scoped-alias.ts"), "typescript");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 3, 83))),
              (std::vector<Loc>{{"src/scoped-alias.ts", 1, 32}}));
}

TEST_F(LspTypeTargets, ExplicitJvmImportWinsBeforeTheCap) {
    const auto source = uri("jvm/Imported.java");
    open(source, slurp(repo() / "jvm/Imported.java"), "java");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 1, 43))),
              (std::vector<Loc>{{"jvm/sampletypes/Widget.kt", 1, 6}}));
}

TEST_F(LspTypeTargets, AVisibleJvmMemberTypeShadowsTheImport) {
    const auto source = uri("jvm/Member.java");
    open(source, slurp(repo() / "jvm/Member.java"), "java");
    EXPECT_EQ(locations(request("textDocument/typeDefinition", at(source, 2, 26))),
              (std::vector<Loc>{{"jvm/Member.java", 1, 28}}));
}

TEST_F(LspNavigation, StructureMethodsAnswerNullBelowTheirTier) {
    const auto notes = uri("notes.txt");
    open(notes, "parseConfig here", "plaintext");
    EXPECT_TRUE(request("textDocument/definition", at(notes, 0, 2)).result().is_null());
    EXPECT_TRUE(
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + notes + R"("}})")
            .result()
            .is_null());
}

} // namespace
} // namespace ulsp::test
