// L3–L5 and the ulsp/* extensions on the polyglot fixture: navigation,
// references, rename (and its refusal), hierarchies, workspace symbols,
// hover, signature help, completion, links and lenses — with the open
// buffer winning over the disk.
#include "lsp_fixture.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace ulsp::test {
namespace {

using Loc = std::tuple<std::string, std::uint32_t, std::uint32_t>; // path suffix, line, character

std::string dump(const Reply& r) {
    rpc::MutDoc d;
    return d.write(d.copy(r.doc->root()));
}

class LspNavigation : public LspFixture {
protected:
    void SetUp() override {
        spit(repo() / "src/shapes.ts", "export interface Shape {\n"
                                       "  area(): number;\n"
                                       "}\n"
                                       "export class Base {}\n"
                                       "export class Square extends Base implements Shape {\n"
                                       "  area(): number { return 1; }\n"
                                       "}\n");
        start();
        settle_index();
        main_ = uri("src/main.ts");
        open(main_, slurp(repo() / "src/main.ts"), "typescript");
    }

    /// `file` relative to the repo, for a location's uri.
    std::string relative(std::string_view location_uri) const {
        const std::string prefix = lsp::path_to_uri(fs::canonical(repo())) + "/";
        return location_uri.starts_with(prefix) ? std::string(location_uri.substr(prefix.size()))
                                                : std::string(location_uri);
    }

    Loc loc(const rpc::JsonValue& uri_value, const rpc::JsonValue& range) const {
        const auto start_pos = range.require("start");
        return {relative(uri_value.as_string()), start_pos.require("line").as_uint32(),
                start_pos.require("character").as_uint32()};
    }

    std::vector<Loc> locations(const Reply& r) const {
        std::vector<Loc> out;
        for (const auto& l : r.result().elements()) {
            out.push_back(loc(l.require("uri"), l.require("range")));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::string main_;
};

class LspCrossFamilyFallback : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/cross_family.py", "family_collision = 1\n");
        spit(repo() / "pkg/cross_family_source.py", "def source():\n    return family_collision\n");
        copy_tree(fs::path(ULSP_POLYGLOT_FIXTURE).parent_path() / "python-navigation", repo());
        LspNavigation::SetUp();
    }
};

TEST_F(LspCrossFamilyFallback, PythonFindsOnlyTheCrossFilePythonDefinition) {
    const auto routing = uri("pkg/cross_family_source.py");
    open(routing, slurp(repo() / "pkg/cross_family_source.py"), "python");
    const Reply r = request("textDocument/definition", at(routing, 1, 14));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/cross_family.py", 0, 0}})) << dump(r);
}

class LspPythonParameterFallback : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/parameter_scope.py", "def render(response_field, obj):\n"
                                                "    print(response_field)\n"
                                                "    print(obj . response_field)\n"
                                                "def clone(obj):\n"
                                                "    return obj.response_field\n"
                                                "import missing_module\n"
                                                "def recurse(tags, obj):\n"
                                                "    recurse(tags=1)\n"
                                                "    missing_module.tags()\n"
                                                "    obj.tags()\n"
                                                "    return tags\n");
        spit(repo() / "pkg/another_scope.py", "def unrelated(response_field):\n    pass\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspPythonParameterFallback, AnAttributeDoesNotFindParametersByName) {
    const auto source = uri("pkg/parameter_scope.py");
    open(source, slurp(repo() / "pkg/parameter_scope.py"), "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 1, 12))),
              (std::vector<Loc>{{"pkg/parameter_scope.py", 0, 11}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(source, 2, 19))).empty());
    EXPECT_TRUE(locations(request("textDocument/definition", at(source, 4, 16))).empty());
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 8, 20))), std::vector<Loc>{});
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 9, 9))), std::vector<Loc>{});
}

class LspKeywordArguments : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/keyword_calls.py", "def f(tags):\n    return tags\n"
                                              "def g(tags):\n    pass\n"
                                              "tags = 0\n"
                                              "def call(tags):\n"
                                              "    f(tags=tags)\n"
                                              "    g(tags=tags)\n"
                                              "    missing(tags=tags)\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspKeywordArguments, KeywordNavigationUsesTheOwningCall) {
    const auto calls = uri("pkg/keyword_calls.py");
    open(calls, slurp(repo() / "pkg/keyword_calls.py"), "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 6, 7))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 0, 6}}));
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 6, 12))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 5, 9}}));
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 7, 7))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 2, 6}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(calls, 8, 13))).empty());

    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + calls + R"("},"position":)" +
                                  position(0, 6) + R"(,"context":{"includeDeclaration":false}})");
    ASSERT_EQ(refs.error(), 0) << refs.message();
    EXPECT_EQ(locations(refs),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 1, 11}, {"pkg/keyword_calls.py", 6, 6}}));

    const auto rename =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + calls + R"("},"position":)" +
                                           position(0, 6) + R"(,"newName":"options"})");
    EXPECT_NE(rename.error(), 0) << dump(rename);
    EXPECT_NE(rename.message().find("index can miss reads"), std::string::npos) << dump(rename);
}

class LspKeywordReceiverCollision : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "keyword_owner.py", "def f(tags):\n    return tags\n");
        spit(repo() / "keyword_caller.py", "import keyword_owner\nimport missing_module\n"
                                           "def use():\n"
                                           "    keyword_owner.f(tags=1)\n"
                                           "    missing_module.f(tags=2)\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspKeywordReceiverCollision, AKeywordCannotBorrowAnotherReceiversCallProof) {
    const auto caller = uri("keyword_caller.py");
    const auto callee = uri("keyword_owner.py");
    open(caller, slurp(repo() / "keyword_caller.py"), "python");
    const auto on_disk = repo() / "keyword_owner.py";
    const auto original = slurp(on_disk);
    spit(on_disk, "# inserted before the indexed parameter\n" + original);
    EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 3, 21))).empty());
    spit(on_disk, original);
    open(callee, original, "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(caller, 3, 21))),
              (std::vector<Loc>{{"keyword_owner.py", 0, 6}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 4, 22))).empty());
    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + callee + R"("},"position":)" +
                                  position(0, 6) + R"(,"context":{"includeDeclaration":false}})");
    EXPECT_EQ(locations(refs),
              (std::vector<Loc>{{"keyword_caller.py", 3, 20}, {"keyword_owner.py", 1, 11}}));
    const auto expect_dirty_callee_rejected = [&](const std::string& text, std::int64_t version) {
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + callee +
                                             R"(","version":)" + std::to_string(version) +
                                             R"(},"contentChanges":[{"text":)" + json_string(text) +
                                             "}]}");
        (void)request("textDocument/documentSymbol",
                      R"({"textDocument":{"uri":")" + callee + R"("}})");
        EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 3, 21))).empty());
    };
    expect_dirty_callee_rejected("def f(tags=0, /, **kw):\n    return tags\n", 2);
    expect_dirty_callee_rejected("def f(tags):\n    return tags\nf = lambda **kw: 0\n", 3);
}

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
    // `store.get(...)`: `store` has no proven type, so the call is a candidate edge.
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
    const auto at_c = labels(4, 9);            // `  const c|onfig`
    EXPECT_TRUE(at_c.contains("const"));       // a grammar keyword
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

TEST_F(LspCrossFamilyFallback, PythonDefinitionIgnoresSameNameInOtherLanguages) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `tags` at line 13, column 23. YAML, a Markdown heading and TOML all
    // define `tags`; only the Python def may answer.
    const Reply r = request("textDocument/definition", at(routing, 12, 23));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/routing.py", 3, 0}})) << dump(r);
}

TEST_F(LspCrossFamilyFallback, PythonDefinitionIgnoresSameNameFromYamlAndMarkdown) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `API_TOKEN` is a Python constant, a YAML env key and a Markdown heading.
    // A Python definition request must not return either non-Python location.
    const Reply r = request("textDocument/definition", at(routing, 16, 11));
    ASSERT_EQ(r.error(), 0) << r.message();
    ASSERT_TRUE(r.result().is_array()) << dump(r);
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/routing.py", 4, 0}})) << dump(r);
}

TEST_F(LspCrossFamilyFallback, UnresolvedPythonReferenceDoesNotFallBackToOtherLanguages) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `missing_symbol` has no Python definition, but a Markdown heading of
    // that name is indexed. The exact-name fallback must not guess it.
    const Reply r = request("textDocument/definition", at(routing, 20, 11));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().elements().empty()) << dump(r);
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
