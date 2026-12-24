// Go to definition at a name that says two things at once: a JSX tag, which no variable of
// its name has to do with, and a name in a pattern, which binds a variable and reads a field.
// A rename and the references there are the variable's, never the field's.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <string_view>

namespace ulsp::test {
namespace {

const std::map<std::string, std::string, std::less<>>& sources() {
    static const std::map<std::string, std::string, std::less<>> all{
        {"src/elements.ts", "export interface IntrinsicElements {\n"
                            "  p: object\n"
                            "  hr: object\n"
                            "  style: object\n"
                            "  option: object\n"
                            "}\n"},
        {"src/css.ts", "export const style = 'a'\n"},
        {"src/card.tsx", "export function Card() { return null }\n"},
        {"src/view.tsx", "import { style } from './css'\n"
                         "import { Card } from './card'\n"
                         "const video = 1\n"
                         "export function View(all: string[]) {\n"
                         "  const p = style\n"
                         "  const list = all.map((option) => <option value={option} />)\n"
                         "  return <p><style>{p}</style><hr /><Card>{list}</Card><video /></p>\n"
                         "}\n"},
        {"src/route.ts", "export interface Base { url: string }\n"
                         "export interface Route { method: string; path: string; base: Base }\n"
                         "export class Box { size = 1; open() { return 1 } }\n"
                         "export function make(): Route { return all[0] }\n"
                         "const all: Route[] = []\n"},
        {"src/use.ts",
         "import { Box, make, type Route } from './route'\n"
         "let path = ''\n"
         "export function one(data: Route) {\n"
         "  const { method, path: where } = data\n"
         "  return method + where\n"
         "}\n"
         "export function two({ method: verb, path = '/' }: Route) { return verb + path }\n"
         "export function three() {\n"
         "  const { base: { url } } = make()\n"
         "  const { size, open } = new Box()\n"
         "  return url + size + open()\n"
         "}\n"
         "export function four(unknown: any) {\n"
         "  const { method, path: other } = unknown\n"
         "  return method + other\n"
         "}\n"
         "export function five(data: Route) {\n"
         "  ({ path } = data)\n"
         "  return path\n"
         "}\n"
         "let total = 0\n"
         "export function six(unknown: any) { ({ total } = unknown) }\n"},
        {"src/plain.js", "class Till { constructor() { this.a = 1 } count() { return 1 } }\n"
                         "function use() {\n"
                         "  const { count } = new Till()\n"
                         "  return count()\n"
                         "}\n"},
        {"src/point.rs", "pub struct Point { pub x: i32, pub y: i32 }\n"
                         "pub fn sum(p: Point) -> i32 {\n"
                         "    let Point { x, y: down } = p;\n"
                         "    x + down\n"
                         "}\n"},
        {"src/lid.swift", "struct Lid {\n"
                          "  var name: String?\n"
                          "  func show() {\n"
                          "    let title: String? = name\n"
                          "    if let title {\n"
                          "      print(title)\n"
                          "    }\n"
                          "    if let name {\n"
                          "      print(name)\n"
                          "    }\n"
                          "  }\n"
                          "}\n"},
    };
    return all;
}

class LspPatternDefinition : public LspNavigation {
protected:
    void SetUp() override {
        for (const auto& [file, text] : sources()) {
            spit(repo() / file, text);
        }
        LspNavigation::SetUp();
        for (const auto& [file, text] : sources()) {
            const auto end = file.substr(file.rfind('.') + 1);
            open(uri(file), text,
                 end == "ts"    ? "typescript"
                 : end == "tsx" ? "typescriptreact"
                 : end == "js"  ? "javascript"
                 : end == "rs"  ? "rust"
                                : "swift");
        }
    }

    /// The place `|` stands at in `snippet`, whose text is in `file` once.
    Loc place(const std::string& file, std::string snippet) const {
        const auto bar = snippet.find('|');
        snippet.erase(bar, 1);
        const auto& text = sources().at(file);
        const auto at = text.find(snippet);
        EXPECT_NE(at, std::string::npos) << file << ": " << snippet;
        EXPECT_EQ(text.find(snippet, at + 1), std::string::npos) << file << ": " << snippet;
        const auto before = std::string_view(text).substr(0, at + bar);
        const auto line = std::ranges::count(before, '\n');
        return {file, static_cast<std::uint32_t>(line),
                static_cast<std::uint32_t>(before.size() - (before.rfind('\n') + 1))};
    }

    std::vector<Loc> definition(const std::string& file, const std::string& snippet) {
        const auto [path, line, column] = place(file, snippet);
        return locations(request("textDocument/definition", at(uri(file), line, column)));
    }

    /// Where a rename at the place edits, by position; what it says when it refuses.
    std::vector<Loc> renamed(const std::string& file, const std::string& snippet,
                             std::string* refusal = nullptr,
                             std::vector<std::string>* written = nullptr) {
        const auto [path, line, column] = place(file, snippet);
        auto params = at(uri(file), line, column);
        params.pop_back();
        const auto reply = request("textDocument/rename", params + R"(,"newName":"other_name"})");
        std::vector<Loc> out;
        if (refusal != nullptr) {
            *refusal = reply.message();
        }
        if (reply.error() != 0) {
            return out;
        }
        for (const auto& source : sources()) {
            const auto edits = reply.result().require("changes").field(uri(source.first));
            for (const auto& edit :
                 edits.present() ? edits.elements() : std::vector<rpc::JsonValue>{}) {
                const auto start = edit.require("range").require("start");
                out.emplace_back(source.first, start.require("line").as_uint32(),
                                 start.require("character").as_uint32());
                if (written != nullptr) {
                    written->emplace_back(edit.require("newText").as_string());
                }
            }
        }
        std::ranges::sort(out);
        return out;
    }
};

TEST_F(LspPatternDefinition, ATagGoesToItsElementAndNeverToItself) {
    const std::string view = "src/view.tsx";
    const std::string types = "src/elements.ts";
    EXPECT_EQ(definition(view, "return <|p>"), (std::vector{place(types, "|p: object")}));
    EXPECT_EQ(definition(view, "<video /></|p>"), (std::vector{place(types, "|p: object")}));
    EXPECT_EQ(definition(view, "<|hr />"), (std::vector{place(types, "|hr: object")}));
    // Whatever this file calls `style`.
    EXPECT_EQ(definition(view, "<p><|style>"), (std::vector{place(types, "|style: object")}));
    EXPECT_EQ(definition(view, "</|style>"), (std::vector{place(types, "|style: object")}));
    EXPECT_EQ(definition(view, "<|Card>"), (std::vector{place("src/card.tsx", "function |Card")}));
    EXPECT_EQ(definition(view, "</|Card>"), (std::vector{place("src/card.tsx", "function |Card")}));
    // No entry: not the variable of its name.
    EXPECT_EQ(definition(view, "<|video />"), std::vector<Loc>{});
}

TEST_F(LspPatternDefinition, ATagHidesNoVariableInItsAttributes) {
    const std::string view = "src/view.tsx";
    EXPECT_EQ(definition(view, "value={|option}"), (std::vector{place(view, "map((|option)")}));
    EXPECT_EQ(definition(view, "<|option value"),
              (std::vector{place("src/elements.ts", "|option: object")}));
    EXPECT_EQ(renamed(view, "map((|option)"),
              (std::vector{place(view, "map((|option)"), place(view, "value={|option}")}));
}

TEST_F(LspPatternDefinition, ARenameNeverLeavesATagBehind) {
    std::string refusal;
    EXPECT_EQ(renamed("src/view.tsx", "return <|p>", &refusal), std::vector<Loc>{});
    EXPECT_NE(refusal.find("refused"), std::string::npos) << refusal;
    // From the entry it is the same: the tags are uses no edge explains.
    EXPECT_EQ(renamed("src/elements.ts", "|p: object", &refusal), std::vector<Loc>{});
    EXPECT_NE(refusal.find("src/view.tsx:7"), std::string::npos) << refusal;
    // The variable of the name is not the tag's.
    EXPECT_EQ(renamed("src/view.tsx", "const |p = style"),
              (std::vector{place("src/view.tsx", "const |p = style"),
                           place("src/view.tsx", "<style>{|p}")}));
}

TEST_F(LspPatternDefinition, AHighlightAtATagMarksTheTags) {
    const std::string view = "src/view.tsx";
    const auto [path, line, column] = place(view, "return <|p>");
    const auto reply = request("textDocument/documentHighlight", at(uri(view), line, column));
    std::vector<Loc> marked;
    for (const auto& item : reply.result().elements()) {
        const auto start = item.require("range").require("start");
        marked.emplace_back(view, start.require("line").as_uint32(),
                            start.require("character").as_uint32());
    }
    EXPECT_EQ(marked, (std::vector{place(view, "return <|p>"), place(view, "<video /></|p>")}));
}

TEST_F(LspPatternDefinition, ANameInADestructuringGoesToTheProperty) {
    const std::string use = "src/use.ts";
    const std::string route = "src/route.ts";
    const auto method = place(route, "|method: string");
    const auto path = place(route, "|path: string");
    EXPECT_EQ(definition(use, "const { |method, path: where }"), std::vector{method});
    EXPECT_EQ(definition(use, "const { method, |path: where }"), std::vector{path});
    EXPECT_EQ(definition(use, "two({ |method: verb"), std::vector{method});
    EXPECT_EQ(definition(use, "verb, |path = '/' }"), std::vector{path});
    EXPECT_EQ(definition(use, "const { |base: {"), (std::vector{place(route, "|base: Base")}));
    EXPECT_EQ(definition(use, "base: { |url }"), (std::vector{place(route, "|url: string")}));
    EXPECT_EQ(definition(use, "const { |size, open }"), (std::vector{place(route, "|size = 1")}));
    EXPECT_EQ(definition(use, "const { size, |open }"), (std::vector{place(route, "|open() {")}));
    EXPECT_EQ(definition("src/plain.js", "const { |count }"),
              (std::vector{place("src/plain.js", "|count() { return 1")}));
}

TEST_F(LspPatternDefinition, OfAValueOfAnUnknownTypeItIsTheVariable) {
    const std::string use = "src/use.ts";
    EXPECT_EQ(definition(use, "const { |method, path: other }"),
              (std::vector{place(use, "const { |method, path: other }")}));
    // A key binds nothing: never the `path` of this file, which is a variable.
    const auto key = definition(use, "const { method, |path: other }");
    EXPECT_TRUE(std::ranges::find(key, place(use, "let |path")) == key.end());
    // What it names after it is the variable, in every pattern.
    EXPECT_EQ(definition(use, "path: |where }"), (std::vector{place(use, "path: |where }")}));
    EXPECT_EQ(definition(use, "return |method + where"),
              (std::vector{place(use, "const { |method, path: where }")}));
}

TEST_F(LspPatternDefinition, ItsRenameAndReferencesAreTheVariables) {
    const std::string use = "src/use.ts";
    const std::vector both{place(use, "const { |method, path: where }"),
                           place(use, "return |method + where")};
    EXPECT_EQ(renamed(use, "const { |method, path: where }"), both);
    const auto [file, line, column] = both.front();
    auto params = at(uri(use), line, column);
    params.pop_back();
    EXPECT_EQ(locations(request("textDocument/references",
                                params + R"(,"context":{"includeDeclaration":true}})")),
              both);
    const std::string point = "src/point.rs";
    EXPECT_EQ(renamed(point, "Point { |x, y: down }"),
              (std::vector{place(point, "Point { |x, y: down }"), place(point, "|x + down")}));
}

TEST_F(LspPatternDefinition, APatternThatAssignsDeclaresNothing) {
    const std::string use = "src/use.ts";
    const auto declared = place(use, "let |path");
    EXPECT_EQ(definition(use, "return |path\n"), std::vector{declared});
    const std::vector uses{declared, place(use, "({ |path } = data)"),
                           place(use, "return |path\n")};
    for (const auto* at : {"let |path", "({ |path } = data)", "return |path\n"}) {
        SCOPED_TRACE(at);
        std::vector<std::string> written;
        EXPECT_EQ(renamed(use, at, nullptr, &written), uses);
        EXPECT_EQ(std::ranges::count(written, "path: other_name"), 1);
        EXPECT_EQ(std::ranges::count(written, "other_name"), 2);
    }
    EXPECT_EQ(definition(use, "({ |path } = data)"),
              (std::vector{place("src/route.ts", "|path: string")}));
    EXPECT_EQ(definition(use, "({ |total } = unknown)"), (std::vector{place(use, "let |total")}));
}

TEST_F(LspPatternDefinition, InRustItIsTheFieldAndInSwiftWhatIsUnwrapped) {
    const std::string point = "src/point.rs";
    EXPECT_EQ(definition(point, "Point { |x, y: down }"),
              (std::vector{place(point, "pub |x: i32")}));
    EXPECT_EQ(definition(point, "x, |y: down }"), (std::vector{place(point, "pub |y: i32")}));
    EXPECT_EQ(definition(point, "|x + down"), (std::vector{place(point, "Point { |x, y: down }")}));
    const std::string lid = "src/lid.swift";
    EXPECT_EQ(definition(lid, "if let |title {"), (std::vector{place(lid, "let |title: String?")}));
    EXPECT_EQ(definition(lid, "if let |name {"), (std::vector{place(lid, "var |name: String?")}));
    EXPECT_EQ(definition(lid, "print(|title)"), (std::vector{place(lid, "if let |title {")}));
}

} // namespace
} // namespace ulsp::test
