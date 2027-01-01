// What a client may rely on. `initialize`'s result is a golden: a capability that
// comes, goes or changes is a change of the contract (docs/engine/lsp.md), seen in a
// diff. And every capability it announces is asked for in five languages, on a
// project a person might have open: one that answers nothing is not one to announce.
#include "lsp_navigation_fixture.hpp"

#include <yyjson.h>

#include <cstdlib>
#include <map>
#include <set>

namespace ulsp::test {
namespace {

/// `json` with one member or element a line, two spaces a level.
std::string pretty(const std::string& json) {
    std::string out;
    std::string indent = "\n";
    bool quoted = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (quoted || c == '"') {
            out += c;
            if (c == '\\') {
                out += json[++i];
            } else if (c == '"') {
                quoted = !quoted;
            }
        } else if (c == '{' || c == '[') {
            indent += "  ";
            out += c + indent;
        } else if (c == '}' || c == ']') {
            indent.resize(indent.size() - 2);
            out += indent + c;
        } else {
            out += c;
            out += c == ',' ? indent : c == ':' ? " " : "";
        }
    }
    return out + "\n";
}

class LspContract : public LspFixture {
protected:
    static std::string text_of(const rpc::JsonValue& value) {
        rpc::MutDoc doc;
        return doc.write(doc.copy(value));
    }
};

TEST_F(LspContract, InitializeAnswersTheGolden) {
    const auto result = start();
    ASSERT_EQ(init_.error(), 0) << init_.message();
    EXPECT_EQ(result.require("serverInfo").require("name").as_string(), "ulsp");
    const auto actual = pretty(text_of(result.require("capabilities")));
    const fs::path golden = fs::path(ULSP_LSP_SESSIONS) / "initialize.golden";
    if (std::getenv("ULSP_UPDATE_GOLDEN") != nullptr) { // NOLINT(concurrency-mt-unsafe)
        spit(golden, actual);
        return;
    }
    EXPECT_EQ(actual, slurp(golden))
        << "the contract changed; rewrite it with `bin/dev golden engine_lsp_contract`";
}

struct Encoding {
    const char* offered;
    const char* chosen;
};

class LspEncoding : public LspContract, public testing::WithParamInterface<Encoding> {};

TEST_P(LspEncoding, IsTheOneTheClientPrefersOfThoseServed) {
    const auto result = start(GetParam().offered);
    EXPECT_EQ(result.require("capabilities").require("positionEncoding").as_string(),
              GetParam().chosen);
}

INSTANTIATE_TEST_SUITE_P(Offers, LspEncoding,
                         testing::Values(Encoding{R"(["utf-16"])", "utf-16"},
                                         Encoding{R"(["utf-8","utf-16"])", "utf-8"},
                                         Encoding{R"(["utf-32","utf-16"])", "utf-32"},
                                         Encoding{R"([])", "utf-16"}),
                         [](const auto& test) { return "Offer" + std::to_string(test.index); });

// ---- every capability, asked

/// A file with a place marked `«name»` before each name asked about.
struct Project {
    std::string name;
    std::string language;
    std::string path;
    std::string text;
    std::map<std::string, std::string> also = {}; // other files
};

void PrintTo(const Project& p, std::ostream* out) {
    *out << p.name;
}

const std::vector<Project>& projects() {
    static const std::vector<Project> kProjects{
        {"TypeScript",
         "typescript",
         "src/app.ts",
         "import { helper } from \"./helper\";\n\n"
         "export interface «base»Animal {\n  speak(loud: number): string;\n}\n\n"
         "export class «class»Dog implements Animal {\n  «method»speak(loud: number): string {\n"
         "    return helper(loud);\n  }\n}\n\n"
         "export function «caller»run(): string {\n  const «var»dog = new Dog();\n"
         "  return dog.«call»speak(«arg»1);\n}\n",
         {{"src/helper.ts",
           "export function helper(n: number): string {\n  return String(n);\n}\n"}}},
        {"Python",
         "python",
         "pkg/app.py",
         "from pkg.helper import helper\n\n\n"
         "class «base»Animal:\n    def rest(self):\n        return 0\n\n\n"
         "class «class»Dog(Animal):\n    def «method»speak(self, loud):\n"
         "        return helper(loud)\n\n\n"
         "def «caller»run():\n    «var»dog = Dog()\n    return dog.«call»speak(«arg»1)\n",
         {{"pkg/helper.py", "def helper(n):\n    return str(n)\n"}}},
        {"Go",
         "go",
         "shop/app.go",
         "package shop\n\ntype «base»Animal interface {\n\tSpeak(loud int) string\n}\n\n"
         "type «class»Dog struct {\n\tAnimal\n\tName string\n}\n\n"
         "func (d *Dog) «method»Speak(loud int) string {\n\treturn helper(loud)\n}\n\n"
         "func «caller»Run() string {\n\t«var»dog := &Dog{}\n\treturn dog.«call»Speak(«arg»1)\n}\n",
         {{"shop/helper.go", "package shop\n\nfunc helper(n int) string {\n\treturn \"\"\n}\n"}}},
        {"Rust", "rust", "src/app.rs",
         "pub trait «base»Animal {\n    fn rest(&self) -> u32;\n}\n\n"
         "pub struct «class»Dog {\n    pub age: u32,\n}\n\n"
         "impl Animal for Dog {\n    fn rest(&self) -> u32 {\n        self.age\n    }\n}\n\n"
         "impl Dog {\n    pub fn «method»speak(&self, loud: u32) -> u32 {\n        helper(loud)\n"
         "    }\n}\n\n"
         "pub fn «caller»run() -> u32 {\n    let «var»dog = Dog { age: 1 };\n"
         "    dog.«call»speak(«arg»1)\n}\n\nfn helper(n: u32) -> u32 {\n    n\n}\n"},
        {"Java", "java", "src/App.java",
         "interface «base»Animal {\n  String speak(int loud);\n}\n\n"
         "class «class»Dog implements Animal {\n  public String «method»speak(int loud) {\n"
         "    return helper(loud);\n  }\n\n  String helper(int n) {\n    return \"\";\n  }\n}\n\n"
         "class App {\n  String «caller»run() {\n    var «var»dog = new Dog();\n"
         "    return dog.«call»speak(«arg»1);\n  }\n}\n"},
    };
    return kProjects;
}

class LspCapabilities : public LspNavigation, public testing::WithParamInterface<Project> {
protected:
    void SetUp() override {
        const Project& p = GetParam();
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        const std::string_view marked = p.text;
        for (std::size_t i = 0; i < marked.size();) {
            if (marked.substr(i).starts_with("«")) {
                const auto close = marked.find("»", i);
                places_.emplace(marked.substr(i + 2, close - i - 2), std::pair(line, column));
                i = close + 2;
                continue;
            }
            text_ += marked[i];
            column = marked[i] == '\n' ? 0 : column + 1;
            line += marked[i] == '\n' ? 1U : 0U;
            ++i;
        }
        spit(repo() / p.path, text_);
        for (const auto& [path, text] : p.also) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        doc_ = uri(p.path);
        open(doc_, text_, p.language);
    }

    std::string there(const std::string& mark, const std::string& more = "") const {
        const auto [line, column] = places_.at(mark);
        std::string params = at(doc_, line, column);
        params.pop_back();
        return params + (more.empty() ? "" : "," + more) + "}";
    }

    std::string document(const std::string& more = "") const {
        return R"({"textDocument":{"uri":")" + doc_ + "\"}" + (more.empty() ? "" : "," + more) +
               "}";
    }

    /// The answer, which is an error or nothing only when the capability does not work.
    Reply answered(const std::string& method, const std::string& params) {
        Reply reply = request(method, params);
        EXPECT_EQ(reply.error(), 0) << method << ": " << reply.message();
        const auto result = reply.result();
        const bool nothing = result.is_null() || (result.is_array() && result.elements().empty());
        EXPECT_FALSE(nothing) << method << " answered nothing: " << dump(reply);
        return reply;
    }

    std::string first(const Reply& reply) const {
        rpc::MutDoc doc;
        const auto items = reply.result().elements();
        return items.empty() ? "null" : doc.write(doc.copy(*items.begin()));
    }

    std::string text_;
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>, std::less<>> places_;
    std::string doc_;
};

TEST_P(LspCapabilities, EachOneAnnouncedAnswers) {
    const std::string whole =
        R"("range":{"start":{"line":0,"character":0},"end":)" +
        position(static_cast<std::uint32_t>(std::ranges::count(text_, '\n')), 0) + "}";
    const auto prepared = [this](const std::string& kind, const std::string& mark) {
        return R"({"item":)" +
               first(answered("textDocument/prepare" + kind + "Hierarchy", there(mark))) + "}";
    };
    const std::map<std::string, std::function<void()>> walks{
        {"hoverProvider",
         [&] {
             // One method has the name: nothing to warn of.
             const auto text = dump(answered("textDocument/hover", there("call")));
             EXPECT_EQ(text.find("same-name"), std::string::npos) << text;
         }},
        {"signatureHelpProvider", [&] { answered("textDocument/signatureHelp", there("arg")); }},
        {"inlayHintProvider", [&] { answered("textDocument/inlayHint", document(whole)); }},
        {"completionProvider", [&] { answered("textDocument/completion", there("call")); }},
        {"definitionProvider", [&] { answered("textDocument/definition", there("call")); }},
        {"declarationProvider", [&] { answered("textDocument/declaration", there("call")); }},
        {"typeDefinitionProvider", [&] { answered("textDocument/typeDefinition", there("var")); }},
        {"implementationProvider", [&] { answered("textDocument/implementation", there("base")); }},
        {"referencesProvider",
         [&] {
             for (const std::string mark : {"method", "call", "class"}) {
                 const auto found =
                     locations(answered("textDocument/references",
                                        there(mark, R"("context":{"includeDeclaration":true})")));
                 EXPECT_EQ(std::ranges::adjacent_find(found), found.end())
                     << mark << ": a place is listed twice";
             }
         }},
        {"documentHighlightProvider",
         [&] { answered("textDocument/documentHighlight", there("var")); }},
        {"renameProvider",
         [&] {
             answered("textDocument/prepareRename", there("var"));
             answered("textDocument/rename", there("var", R"("newName":"hound")"));
             answered("textDocument/rename", there("caller", R"("newName":"runAll")"));
         }},
        {"documentSymbolProvider", [&] { answered("textDocument/documentSymbol", document()); }},
        {"foldingRangeProvider", [&] { answered("textDocument/foldingRange", document()); }},
        {"selectionRangeProvider",
         [&] {
             const auto [line, column] = places_.at("call");
             answered("textDocument/selectionRange",
                      document(R"("positions":[)" + position(line, column) + "]"));
         }},
        {"semanticTokensProvider",
         [&] {
             const auto full = answered("textDocument/semanticTokens/full", document());
             EXPECT_FALSE(full.result().require("data").elements().empty());
             answered("textDocument/semanticTokens/full/delta",
                      document(R"("previousResultId":")" +
                               std::string(full.result().require("resultId").as_string()) + "\""));
             const auto range = answered("textDocument/semanticTokens/range", document(whole));
             EXPECT_FALSE(range.result().require("data").elements().empty());
         }},
        {"codeLensProvider", [&] { answered("textDocument/codeLens", document()); }},
        {"diagnosticProvider",
         [&] {
             const auto report = answered("textDocument/diagnostic", document());
             EXPECT_EQ(report.result().require("kind").as_string(), "full");
             EXPECT_TRUE(report.result().require("items").elements().empty());
         }},
        {"documentLinkProvider",
         [&] {
             const auto links = request("textDocument/documentLink", document());
             EXPECT_EQ(links.error(), 0) << links.message();
             if (text_.find("import {") != std::string::npos) {
                 EXPECT_FALSE(links.result().elements().empty());
             }
         }},
        {"workspaceSymbolProvider", [&] { answered("workspace/symbol", R"({"query":"Dog"})"); }},
        {"callHierarchyProvider",
         [&] {
             answered("callHierarchy/incomingCalls", prepared("Call", "method"));
             answered("callHierarchy/outgoingCalls", prepared("Call", "caller"));
         }},
        {"typeHierarchyProvider",
         [&] {
             answered("typeHierarchy/supertypes", prepared("Type", "class"));
             answered("typeHierarchy/subtypes", prepared("Type", "base"));
         }},
    };
    std::set<std::string> announced;
    const auto capabilities = init_.result().require("capabilities");
    yyjson_obj_iter members = yyjson_obj_iter_with(capabilities.raw());
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&members)) != nullptr;) {
        const std::string name(yyjson_get_str(key));
        if (name.ends_with("Provider")) {
            announced.insert(name);
        }
    }
    for (const auto& name : announced) {
        SCOPED_TRACE(name);
        const auto walk = walks.find(name);
        if (walk == walks.end()) {
            ADD_FAILURE() << "announced, and nothing here asks it";
            continue;
        }
        walk->second();
    }
    for (const auto& [name, walk] : walks) {
        EXPECT_TRUE(announced.contains(name)) << name << " is not announced";
    }
}

INSTANTIATE_TEST_SUITE_P(Projects, LspCapabilities, testing::ValuesIn(projects()),
                         [](const auto& test) { return test.param.name; });

// ---- texts that shift offsets

struct Text {
    std::string name;
    std::string before; // the lines above the function
    std::string indent;
    std::string line_end;
};

class LspTexts : public LspNavigation, public testing::WithParamInterface<Text> {};

TEST_P(LspTexts, PositionsAreRightInABufferTheDiskDoesNotHave) {
    const Text& t = GetParam();
    const auto file = uri("src/texts.ts");
    spit(repo() / "src/texts.ts", "export const other = 1;\n");
    const std::string emoji = "\U0001F600"; // two UTF-16 units
    const std::string text = t.before + "function f(total: number) {" + t.line_end + t.indent +
                             "const s = \"" + emoji + "\"; return total;" + t.line_end + "}" +
                             t.line_end;
    open(file, text, "typescript");
    const auto line = static_cast<std::uint32_t>(std::ranges::count(t.before, '\n'));
    // `const s = "xx"; return ` is 23 units.
    const auto column = static_cast<std::uint32_t>(t.indent.size()) + 23;
    EXPECT_EQ(locations(request("textDocument/definition", at(file, line + 1, column))),
              (std::vector<Loc>{{"src/texts.ts", line, 11}}));
    const auto renamed =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + file + R"("},"position":)" +
                                           position(line + 1, column) + R"(,"newName":"sum"})");
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(changed(renamed), std::set{file});
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ends;
    for (const auto& edit : renamed.result().require("changes").require(file).elements()) {
        const auto end = edit.require("range").require("end");
        ends.emplace_back(end.require("line").as_uint32(), end.require("character").as_uint32());
    }
    std::ranges::sort(ends);
    EXPECT_EQ(ends, (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{line, 16},
                                                                          {line + 1, column + 5}}));
}

INSTANTIATE_TEST_SUITE_P(
    Shapes, LspTexts,
    testing::Values(Text{"Plain", "", "  ", "\n"}, Text{"Crlf", "// a\r\n// b\r\n", "  ", "\r\n"},
                    Text{"Tabs", "", "\t\t", "\n"},
                    Text{"EmojiAbove", "// \U0001F600\U0001F600\n", "  ", "\n"}),
    [](const auto& test) { return test.param.name; });

TEST_F(LspNavigation, AFileOutsideTheWorkspaceAnswersFromItsBuffer) {
    const auto outside = lsp::path_to_uri(fs::canonical(scratch_.path()) / "elsewhere.ts");
    open(outside, "function f(total: number) { return total; }\n", "typescript");
    const auto found = request("textDocument/definition", at(outside, 0, 36));
    ASSERT_EQ(found.error(), 0) << found.message();
    ASSERT_FALSE(found.result().elements().empty()) << dump(found);
    for (const auto& method : {"hover", "completion", "documentHighlight", "documentSymbol"}) {
        EXPECT_EQ(request("textDocument/" + std::string(method), at(outside, 0, 36)).error(), 0)
            << method;
    }
}

} // namespace
} // namespace ulsp::test
