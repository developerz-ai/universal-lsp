// Which definition of a text that is open is the one of the text that was indexed, and what is left
// of what the index said of a file where neither is there any more: an overload, a second
// definition of the name, an import that was deleted, a text of no language.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspUnsavedMatches : public LspBuffers {
protected:
    void SetUp() override {
        show({{"moor/a.ts", "export function dock() { return 1; }\n"},
              {"moor/use.ts",
               "import { dock } from './a';\nexport function run() {\n  return dock();\n}\n"},
              {"moor/till.ts", "export class Till { moor() { return 1; } }\n"},
              {"moor/typed.ts", "import { Till } from './till';\n"
                                "export function typed(it: Till) {\n  it.moor();\n}\n"},
              {"moor/heave.py", "def heave(a):\n    return a\n\n\nheave(1)\n\n\n"
                                "def heave(a, b):\n    return b\n\n\nheave(1, 2)\n"},
              {"berth.py", "class Till:\n    pass\n"},
              {"crane.py", "class Till:\n    pass\n"},
              {"user.py", "import berth\nimport crane\n\n\ndef go(one, two):\n    return one\n"},
              {"dock/trimmer.cpp", "int trimmer(int);\nint trimmer(int x) { return x; }\n"},
              {"quay/Hoist.java", "package quay;\nclass Hoist {\n  void lift(int a) {}\n"
                                  "  void lift(int a, int b) {}\n}\n"}});
    }

    /// What is offered behind the first `before` of the file.
    std::vector<std::string> offered(const std::string& path, const std::string& before) {
        const auto [file, line, character] = spot(path, before);
        const auto end = character + static_cast<std::uint32_t>(before.size());
        const Reply r = request("textDocument/completion", at(uri(file), line, end));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> out;
        if (r.error() == 0 && !r.result().is_null()) {
            for (const auto& item : r.result().require("items").elements()) {
                out.emplace_back(item.require("label").as_string());
            }
        }
        return out;
    }

    /// Where the index has what is called `name`, as the editor shows it.
    Places symbols(const std::string& name) {
        const Reply r = request("workspace/symbol", R"({"query":")" + name + "\"}");
        EXPECT_EQ(r.error(), 0) << r.message();
        Places out;
        for (const auto& hit : r.result().elements()) {
            const auto place = hit.require("location");
            out.push_back(loc(place.require("uri"), place.require("range")));
        }
        std::ranges::sort(out);
        return out;
    }
};

// Both take the same: only their turn says which is which.
TEST_F(LspUnsavedMatches, ADeclarationAndABodyBelowAnOverloadThatWasTyped) {
    auto were = symbols("trimmer");
    ASSERT_FALSE(were.empty());
    edit("dock/trimmer.cpp", "int trimmer(int);", "int trimmer(double);\nint trimmer(int);");
    for (auto& [path, line, character] : were) {
        ++line;
    }
    EXPECT_EQ(symbols("trimmer"), were);
}

// With the parameters of the second the first is not the second.
TEST_F(LspUnsavedMatches, TheFirstOfTwoOfPythonIsThatOneByWhateverParameters) {
    const Places both{spot("moor/heave.py", "heave"), spot("moor/heave.py", "heave", 2)};
    ASSERT_EQ(symbols("heave"), both);
    edit("moor/heave.py", "heave(a):", "heave(a, b):");
    EXPECT_EQ(symbols("heave"), both);
}

// The item says which it was. One less is there, and nobody tells that it is another.
TEST_F(LspUnsavedMatches, AnItemOfAnOverloadThatWasDeletedIsNoneOfTheOthers) {
    const auto [path, line, character] = spot("quay/Hoist.java", "lift");
    const Reply prepared =
        request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
    ASSERT_EQ(prepared.result().elements().size(), 1U) << dump(prepared);
    rpc::MutDoc d;
    const std::string params =
        R"({"item":)" + d.write(d.copy(prepared.result().elements().at(0))) + "}";
    edit("quay/Hoist.java", "lift(int a) ", "lift(long a) ");
    const Reply changed_in_place = request("callHierarchy/incomingCalls", params);
    EXPECT_FALSE(changed_in_place.result().is_null()) << dump(changed_in_place);
    edit("quay/Hoist.java", "  void lift(long a) {}\n", "");
    const Reply gone = request("callHierarchy/incomingCalls", params);
    EXPECT_TRUE(gone.result().is_null()) << dump(gone);
}

// The edges of the file are of a `Till` that nothing in the text brings any more.
TEST_F(LspUnsavedMatches, ATypeWhoseImportWasDeletedHasNoMembers) {
    EXPECT_EQ(offered("moor/typed.ts", "it."), std::vector<std::string>{"moor"});
    edit("moor/typed.ts", "import { Till } from './till';\n", "");
    EXPECT_EQ(offered("moor/typed.ts", "it."), std::vector<std::string>{});
}

// `berth.Till` and `crane.Till` got one answer, that of the first `Till`.
TEST_F(LspUnsavedMatches, TwoTypesOfOneNameInStringsAreTwo) {
    edit("user.py", "go(one, two)", "go(one: \"berth.Till\", two: \"crane.Till\")");
    const auto till = spot("berth.py", "Till");
    EXPECT_EQ(renamed(till), (Places{till, spot("user.py", "Till")})) << refusal(till);
    const auto other = spot("crane.py", "Till");
    EXPECT_EQ(renamed(other), (Places{other, spot("user.py", "Till", 1)})) << refusal(other);
}

// The editor shows bytes that are no source: nothing in them stands where the index had it.
TEST_F(LspUnsavedMatches, ATextOfNoLanguageHasNothingOfWhatWasIndexed) {
    const auto dock = spot("moor/a.ts", "dock");
    EXPECT_EQ(references(dock).size(), 3U);
    create("moor/use.ts", std::string(1, '\0') + files_.at("moor/use.ts"));
    EXPECT_EQ(references(dock), Places{dock});
    EXPECT_EQ(hierarchy_ends("incomingCalls", "moor/a.ts", 0, 16), Places{});
}

} // namespace
} // namespace ulsp::test
