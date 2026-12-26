// L2: what a document says about itself — symbols, folds, selection ranges,
// semantic tokens (full, delta, range) and debounced syntax diagnostics.
#include "analysis/parse/language_registry.hpp"
#include "lsp_fixture.hpp"

#include <set>

namespace ulsp::test {
namespace {

class LspSyntax : public LspFixture {
protected:
    void SetUp() override { start(R"(["utf-16"])"); }

    std::string doc(const std::string& name) const { return uri(name); }

    static std::string text_document(const std::string& u) {
        return R"({"textDocument":{"uri":")" + u + R"("}})";
    }
};

constexpr const char* python = "import os\n"
                               "\n"
                               "class Store:\n"
                               "    def get(self, key):\n"
                               "        return key\n"
                               "\n"
                               "def open_store():\n"
                               "    return Store()\n";

TEST_F(LspSyntax, UnindexedPythonUsesOnlyTheNearestLexicalBinding) {
    const std::string source = "untitled:shadowed.py";
    open(source,
         "def outer(x):\n    def inner(x):\n        return x\n"
         "    def shadow():\n        x = 1\n        return x\n    return 'x'\n",
         "python");
    const auto definitions = [&](std::uint32_t line, std::uint32_t column) {
        return request("textDocument/definition", at(source, line, column)).result().elements();
    };
    const auto parameter = definitions(2, 15);
    ASSERT_EQ(parameter.size(), 1U);
    EXPECT_EQ(parameter.front().require("range").require("start").require("line").as_int(), 1);
    const auto local = definitions(5, 15);
    ASSERT_EQ(local.size(), 1U);
    EXPECT_EQ(local.front().require("range").require("start").require("line").as_int(), 4);
    EXPECT_TRUE(definitions(6, 12).empty());
}

TEST_F(LspSyntax, PythonClosuresUseBindingsAssignedLaterInTheirEnclosingScope) {
    const std::string source = "untitled:closure.py";
    open(source,
         "def outer(x):\n    def middle():\n        def inner():\n"
         "            return x\n        x = 1\n        return inner()\n"
         "    return middle()\n",
         "python");
    const auto response = request("textDocument/definition", at(source, 3, 19));
    const auto locations = response.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("range").require("start").require("line").as_int(), 4);
}

TEST_F(LspSyntax, UnindexedPythonParameterReferencesSkipShadowingParameters) {
    const std::string source = "untitled:references.py";
    open(source,
         "def outer(x):\n    def inner(x):\n        return x\n    return x\n"
         "def sibling(x):\n    return x\n",
         "python");
    const auto response = request(
        "textDocument/references",
        R"({"textDocument":{"uri":")" + source +
            R"("},"position":{"line":0,"character":10},"context":{"includeDeclaration":false}})");
    const auto locations = response.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("range").require("start").require("line").as_int(), 3);
}

TEST_F(LspFixture, EditedPythonParameterReferencesSkipShadowingLambdaParameters) {
    const std::string original = "def outer(x):\n    return x\n";
    spit(repo() / "pkg/references.py", original);
    start(R"(["utf-16"])");
    settle_index();
    const auto source = uri("pkg/references.py");
    open(source, original, "python");
    const std::string edited =
        "def outer(x):\n    defer = lambda x: identity(arg=x)\n    return x\n";
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + source +
                                         R"(","version":2},"contentChanges":[{"text":)" +
                                         json_string(edited) + "}]}");
    const auto response = request(
        "textDocument/references",
        R"({"textDocument":{"uri":")" + source +
            R"("},"position":{"line":0,"character":10},"context":{"includeDeclaration":false}})");
    const auto locations = response.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("range").require("start").require("line").as_int(), 2);
}

TEST_F(LspFixture, PythonParameterReferencesRequireCurrentKeywordEvidence) {
    const std::string owner = "def f(tags):\n    return tags\n";
    const std::string caller = "from keyword_owner import f\nf(tags=1)\n";
    spit(repo() / "keyword_owner.py", owner);
    const auto call_path = repo() / "keyword_call.py";
    spit(call_path, caller);
    start(R"(["utf-16"])");
    settle_index();
    const auto source = uri("keyword_owner.py");
    open(source, owner, "python");
    const auto sites = [&] {
        return request(
                   "textDocument/references",
                   R"({"textDocument":{"uri":")" + source +
                       R"("},"position":{"line":0,"character":7},"context":{"includeDeclaration":false}})")
            .result()
            .elements();
    };
    const auto expect_site = [](const auto& loc, std::string_view expected_uri, std::uint32_t line,
                                std::uint32_t column) {
        EXPECT_EQ(loc.require("uri").as_string(), expected_uri);
        const auto range = loc.require("range");
        EXPECT_EQ(range.require("start").require("line").as_uint32(), line);
        EXPECT_EQ(range.require("start").require("character").as_uint32(), column);
        EXPECT_EQ(range.require("end").require("line").as_uint32(), line);
        EXPECT_EQ(range.require("end").require("character").as_uint32(), column + 4);
    };
    const auto original = sites();
    ASSERT_EQ(original.size(), 2U);
    expect_site(original[0], uri("keyword_call.py"), 1, 2);
    expect_site(original[1], source, 1, 11);

    spit(call_path, "# inserted before the indexed keyword\n" + caller);
    const auto moved_caller = sites();
    ASSERT_EQ(moved_caller.size(), 1U);
    expect_site(moved_caller.front(), source, 1, 11);
    spit(call_path, caller);

    const std::string edited = "def f(tags, /):\n    return tags\n";
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + source +
                                         R"(","version":2},"contentChanges":[{"text":)" +
                                         json_string(edited) + "}]}");
    const auto changed_callee = sites();
    ASSERT_EQ(changed_callee.size(), 1U);
    expect_site(changed_callee.front(), source, 1, 11);
}

TEST_F(LspSyntax, PythonCompletionOffersTheParametersInScope) {
    const std::string source = "untitled:complete.py";
    open(source,
         "def f(customer_token):\n    return customer_tok\n"
         "def g():\n    return customer_tok\n",
         "python");
    const auto labels = [&](std::uint32_t line) {
        std::set<std::string> out;
        for (const auto& item : request("textDocument/completion", at(source, line, 23))
                                    .result()
                                    .require("items")
                                    .elements()) {
            out.emplace(item.require("label").as_string());
        }
        return out;
    };
    EXPECT_TRUE(labels(1).contains("customer_token"));
    EXPECT_FALSE(labels(3).contains("customer_token")); // g cannot see f's parameter
}

TEST_F(LspSyntax, PythonDefaultsReadBindingsFromTheEnclosingFunction) {
    const std::string source = "untitled:defaults.py";
    const std::string header = "    def inner(x, y=x, z: int=x, cb=(lambda x=x: x)):\n";
    open(source, "def outer(x):\n" + header + "        return x\n    return inner\n", "python");
    for (const auto column :
         {header.find("y=x") + 2, header.find("int=x") + 4, header.find("x=x") + 2}) {
        const auto reply =
            request("textDocument/definition", at(source, 1, static_cast<std::uint32_t>(column)));
        const auto locations = reply.result().elements();
        ASSERT_EQ(locations.size(), 1U);
        EXPECT_EQ(locations.front().require("range").require("start").require("line").as_int(), 0);
    }
}

TEST_F(LspSyntax, QuotedPythonTypeAnnotationsKeepDefinitionNavigation) {
    const std::string source = "untitled:annotation.py";
    open(source, "class Target: pass\ndef use() -> \"Target\": pass\n", "python");
    const auto response = request("textDocument/definition", at(source, 1, 15));
    const auto locations = response.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("range").require("start").require("line").as_int(), 0);
}

TEST_F(LspFixture, PythonLocalImportsNavigateToTheImportedDefinition) {
    spit(repo() / "pkg/entity.py", "class Entity: pass\n");
    const std::string text = "def use():\n    from pkg.entity import Entity\n    return Entity()\n";
    spit(repo() / "pkg/use.py", text);
    start(R"(["utf-16"])");
    settle_index();
    const auto source = uri("pkg/use.py");
    open(source, text, "python");
    const auto response = request("textDocument/definition", at(source, 2, 13));
    ASSERT_EQ(response.error(), 0) << response.message();
    const auto locations = response.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("uri").as_string(), uri("pkg/entity.py"));
}

TEST_F(LspSyntax, DocumentSymbolsNestByDefinition) {
    const auto u = doc("pkg/s.py");
    open(u, python, "python");
    const Reply r = request("textDocument/documentSymbol", text_document(u));
    const auto symbols = r.result();
    rpc::MutDoc d;
    ASSERT_EQ(symbols.elements().size(), 2U) << d.write(d.copy(r.doc->root()));
    const auto store = symbols.elements()[0];
    EXPECT_EQ(store.require("name").as_string(), "Store");
    EXPECT_EQ(store.require("kind").as_int(), 5);
    EXPECT_EQ(store.require("selectionRange").require("start").require("character").as_int(), 6);
    const auto get = store.require("children").elements().at(0);
    EXPECT_EQ(get.require("name").as_string(), "get");
    EXPECT_EQ(get.require("kind").as_int(), 6);
    EXPECT_EQ(symbols.elements()[1].require("name").as_string(), "open_store");
}

TEST_F(LspSyntax, RustMacroItemsAppearInThePublicOutline) {
    const auto u = doc("src/lib.rs");
    open(u,
         "macro_rules! cfg_net { ($($item:item)*) => { $( #[cfg(feature = \"net\")] $item )* } }\n"
         "cfg_net! { pub fn connect(addr: &str) {} pub struct Socket { pub fd: u32 } }\n",
         "rust");
    const auto response = request("textDocument/documentSymbol", text_document(u));
    ASSERT_EQ(response.error(), 0) << response.message();
    std::set<std::string> names;
    for (const auto& symbol : response.result().elements()) {
        names.emplace(symbol.require("name").as_string());
    }
    EXPECT_TRUE(names.contains("connect"));
    EXPECT_TRUE(names.contains("Socket"));
}

class LspFlatSymbols : public LspFixture {
protected:
    void SetUp() override {
        start(R"(["utf-16"])", {},
              R"({"documentSymbol":{"hierarchicalDocumentSymbolSupport":false}})");
    }
};

TEST_F(LspFlatSymbols, ForAClientWithoutHierarchy) {
    const auto u = uri("pkg/s.py");
    open(u, python, "python");
    const auto symbols =
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})")
            .result();
    ASSERT_EQ(symbols.elements().size(), 3U);
    EXPECT_EQ(symbols.elements()[1].require("containerName").as_string(), "Store");
    EXPECT_TRUE(symbols.elements()[1].require("location").is_object());
}

TEST_F(LspSyntax, FoldingRangesCoverDefinitionsAndBlocks) {
    const auto u = doc("pkg/s.py");
    open(u, python, "python");
    std::set<std::pair<std::int64_t, std::int64_t>> folds;
    for (const auto& f :
         request("textDocument/foldingRange", text_document(u)).result().elements()) {
        folds.emplace(f.require("startLine").as_int(), f.require("endLine").as_int());
    }
    EXPECT_TRUE(folds.contains({2, 4})) << "class Store";
    EXPECT_TRUE(folds.contains({3, 4})) << "def get";
    EXPECT_TRUE(folds.contains({6, 7})) << "def open_store";
}

TEST_F(LspSyntax, SelectionRangesGrowOutward) {
    const auto u = doc("pkg/s.py");
    open(u, python, "python");
    const auto result =
        request("textDocument/selectionRange",
                R"({"textDocument":{"uri":")" + u + R"("},"positions":[)" + position(4, 16) + "]}")
            .result();
    auto range = result.elements().at(0);
    std::vector<std::pair<std::int64_t, std::int64_t>> starts;
    for (;;) {
        const auto s = range.require("range").require("start");
        starts.emplace_back(s.require("line").as_int(), s.require("character").as_int());
        if (!range.field("parent").present()) {
            break;
        }
        range = range.require("parent");
    }
    EXPECT_EQ(starts.front(), (std::pair<std::int64_t, std::int64_t>{4, 15})); // `key`
    EXPECT_EQ(starts.back(), (std::pair<std::int64_t, std::int64_t>{0, 0}));   // the file
    EXPECT_GE(starts.size(), 4U);
}

TEST_F(LspSyntax, SemanticTokensFullDeltaAndRange) {
    const auto u = doc("pkg/s.py");
    open(u, python, "python");
    const auto legend = init_.result()
                            .require("capabilities")
                            .require("semanticTokensProvider")
                            .require("legend")
                            .require("tokenTypes");
    std::vector<std::string> types;
    for (const auto& t : legend.elements()) {
        types.emplace_back(t.as_string());
    }
    const Reply full = request("textDocument/semanticTokens/full", text_document(u));
    std::vector<std::int64_t> data;
    for (const auto& v : full.result().require("data").elements()) {
        data.push_back(v.as_int());
    }
    ASSERT_EQ(data.size() % 5, 0U);
    ASSERT_GE(data.size(), 5U);
    // The first token is `import`, a keyword, at 0:0 for 6 units.
    EXPECT_EQ((std::vector<std::int64_t>(data.begin(), data.begin() + 3)),
              (std::vector<std::int64_t>{0, 0, 6}));
    EXPECT_EQ(types.at(static_cast<std::size_t>(data[3])), "keyword");

    // Unchanged: the delta is empty. Edited: one edit.
    const std::string id(full.result().require("resultId").as_string());
    const Reply same =
        request("textDocument/semanticTokens/full/delta",
                R"({"textDocument":{"uri":")" + u + R"("},"previousResultId":")" + id + R"("})");
    EXPECT_TRUE(same.result().require("edits").elements().empty());
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + u +
                                         R"(","version":2},"contentChanges":[{"range":{"start":)" +
                                         position(0, 0) + R"(,"end":)" + position(0, 0) +
                                         R"(},"text":"import sys\n"}]})");
    const Reply delta =
        request("textDocument/semanticTokens/full/delta",
                R"({"textDocument":{"uri":")" + u + R"("},"previousResultId":")" +
                    std::string(same.result().require("resultId").as_string()) + R"("})");
    EXPECT_EQ(delta.result().require("edits").elements().size(), 1U);
    // A stale id answers in full.
    const Reply stale =
        request("textDocument/semanticTokens/full/delta",
                R"({"textDocument":{"uri":")" + u + R"("},"previousResultId":"nope"})");
    EXPECT_TRUE(stale.result().require("data").is_array());

    const Reply range = request("textDocument/semanticTokens/range",
                                R"({"textDocument":{"uri":")" + u + R"("},"range":{"start":)" +
                                    position(3, 0) + R"(,"end":)" + position(4, 0) + "}}");
    const auto ranged = range.result().require("data").elements();
    ASSERT_GE(ranged.size(), 5U);
    EXPECT_EQ(ranged[0].as_int(), 3); // first token on line 3 (`class` moved down a line)
}

TEST_F(LspSyntax, EveryGrammarHighlightsWithoutError) {
    for (const auto& language : analysis::parse::LanguageRegistry::builtin().languages()) {
        const auto& extensions = language->spec().extensions;
        if (extensions.empty()) {
            continue;
        }
        const auto u = doc("sample" + extensions.front());
        open(u, "x = 1\n", std::string(language->id()));
        const Reply r = request("textDocument/semanticTokens/full", text_document(u));
        EXPECT_EQ(r.error(), 0) << language->id() << ": " << r.message();
        notify("textDocument/didClose", text_document(u));
    }
}

TEST_F(LspSyntax, DiagnosticsWaitForTheEditsToGoQuiet) {
    const auto u = doc("pkg/broken.py");
    open(u, "def f(:\n    pass\n", "python");
    const auto first = diagnostics(u, 1);
    const auto list = first->root().require("params").require("diagnostics").elements();
    ASSERT_FALSE(list.empty());
    EXPECT_EQ(list[0].require("severity").as_int(), 1);
    EXPECT_EQ(list[0].require("source").as_string(), "ulsp");

    // A burst of edits publishes once, for the last version, and only after the quiet time.
    const std::size_t before = log_.size();
    for (int v = 2; v <= 4; ++v) {
        notify("textDocument/didChange",
               R"({"textDocument":{"uri":")" + u + R"(","version":)" + std::to_string(v) +
                   R"(},"contentChanges":[{"text":"def f():\n    pass\n"}]})");
    }
    // A request on the document's lane runs after its edits.
    EXPECT_EQ(request("textDocument/documentSymbol", text_document(u)).error(), 0);
    EXPECT_EQ(log_.size(), before + 1) << "published before the quiet time";
    const auto clean = diagnostics(u, 4);
    EXPECT_TRUE(clean->root().require("params").require("diagnostics").elements().empty());
}

TEST_F(LspSyntax, MissingTokensAreNamed) {
    const auto u = doc("src/m.ts");
    open(u, "function f() { return (1 + 2; }\n", "typescript");
    const auto d = diagnostics(u, 1);
    std::string messages;
    for (const auto& item : d->root().require("params").require("diagnostics").elements()) {
        messages += std::string(item.require("message").as_string()) + "\n";
    }
    EXPECT_NE(messages.find("syntax error"), std::string::npos) << messages;
}

// The host loads behind `start()`: what a test writes next lands before the walk of that load
// or after it, and is in the index either way.
TEST_F(LspFixture, SettleIndexHasWhatWasWrittenAfterTheLoad) {
    start();
    settle_index(); // the walk is over
    spit(repo() / "src/log.ts", "export function writtenLate(): void {}\n");
    settle_index();
    const auto found = request("workspace/symbol", R"({"query":"writtenLate"})");
    EXPECT_EQ(found.result().elements().size(), 1U);
}

TEST_F(LspSyntax, DeclaredLayerViolationsAreWarnings) {
    spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"src/main.ts\"]\nmay_use = [\"util\"]\n"
                               "[layers.util]\npaths = [\"src/log.ts\", \"src/config.ts\"]\n");
    // The forbidden import below line 1, after an allowed import sharing its
    // stem: the warning sits on the forbidden one.
    spit(repo() / "lib/main.ts", "export const allowed = 1;\n");
    spit(repo() / "src/log.ts",
         "import { allowed } from \"../lib/main\";\n" + slurp(repo() / "src/log.ts"));
    settle_index();
    const auto u = doc("src/log.ts");
    open(u, slurp(repo() / "src/log.ts"), "typescript");
    const auto d = diagnostics(u, 1);
    std::vector<std::string> found;
    for (const auto& item : d->root().require("params").require("diagnostics").elements()) {
        EXPECT_EQ(item.require("severity").as_int(), 2);
        EXPECT_EQ(item.require("code").as_string(), "layer");
        found.push_back(
            std::to_string(item.require("range").require("start").require("line").as_int()) + " " +
            std::string(item.require("message").as_string()));
    }
    EXPECT_EQ(found, (std::vector<std::string>{
                         "1 layer `util` may not use `app`: src/log.ts imports src/main.ts "
                         "(src/main.ts); see ulsp.toml [layers]",
                         "7 layer `util` may not use `app`: restart calls main (src/main.ts:4); "
                         "see ulsp.toml [layers]"}));

    // An unsaved edit: the index's violations no longer describe this text.
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + u +
               R"(","version":2},"contentChanges":[{"text":"export function log(): void {}\n"}]})");
    EXPECT_TRUE(
        diagnostics(u, 2)->root().require("params").require("diagnostics").elements().empty());

    // A broken ulsp.toml never holds back the document's syntax diagnostics.
    spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"src/\"]\nmay_use = [\"nope\"]\n");
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + u +
                                         R"(","version":3},"contentChanges":[{"text":)" +
                                         json_string(slurp(repo() / "src/log.ts")) + "}]}");
    std::vector<std::string> codes;
    for (const auto& item :
         diagnostics(u, 3)->root().require("params").require("diagnostics").elements()) {
        codes.emplace_back(item.require("code").as_string());
    }
    EXPECT_EQ(codes, std::vector<std::string>{"layer-config"});
}

TEST_F(LspSyntax, ClosingClearsDiagnostics) {
    const auto u = doc("pkg/broken.py");
    open(u, "def f(:\n", "python");
    (void)diagnostics(u, 1);
    notify("textDocument/didClose", text_document(u));
    const std::string cleared = log_.wait(
        [&](const rpc::JsonValue& m) {
            const auto p = m.field("params");
            return m.field("method").present() &&
                   m.require("method").as_string() == "textDocument/publishDiagnostics" &&
                   !p.field("version").present() && p.require("uri").as_string() == u;
        },
        "cleared diagnostics");
    EXPECT_NE(cleared.find(R"("diagnostics":[])"), std::string::npos);
}

} // namespace
} // namespace ulsp::test
