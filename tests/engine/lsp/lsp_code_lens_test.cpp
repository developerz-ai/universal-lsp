// The number above a definition is how many places `references` lists of it, in a text that is
// saved and in one that is not. An edge of the index says which function uses it, and not where: a
// function that writes its name for another thing too has a place less than its edge counts.
#include "lsp_unsaved_fixture.hpp"

#include <map>
#include <string>

namespace ulsp::test {
namespace {

class LspCodeLens : public LspBuffers {
protected:
    void SetUp() override {
        show({{"go.mod", "module quay\n\ngo 1.22\n"},
              {"berth/crane.go", "package berth\n\ntype Crane struct{}\n\n"
                                 "func (c *Crane) Name() string { return \"\" }\n\n"
                                 "func Name() string { return \"\" }\n"},
              {"berth/use.go", "package berth\n\nimport \"example.com/far\"\n\n"
                               "func made(s *far.State) *Crane {\n\tvar c far.Crane\n\t_ = c\n"
                               "\treturn &Crane{}\n}\n\n"
                               "func both(c *Crane) string {\n\treturn c.Name() + Name()\n}\n"},
              {"cove/till.py", "class Till:\n    def run(self):\n        return 1\n\n\n"
                               "def dock(till: Till):\n    return till.run()\n"},
              {"quay.ts", "export function moor() { return 1; }\n"
                          "export function tow() { return moor(); }\n"},
              {"all.ts", "import * as quay from './quay';\nimport { moor } from './missing';\n\n"
                         "export function all() { return quay.moor() + moor() + quay.tow(); }\n"}});
    }

    /// The numbers of the file, by the line of the definition.
    std::map<std::uint32_t, std::string> titles(const std::string& path) {
        const Reply r =
            request("textDocument/codeLens", R"({"textDocument":{"uri":")" + uri(path) + R"("}})");
        EXPECT_EQ(r.error(), 0) << r.message();
        std::map<std::uint32_t, std::string> out;
        for (const auto& lens : r.result().elements()) {
            const auto start = lens.require("range").require("start");
            const auto line = start.require("line").as_uint32();
            const Reply uses =
                request("textDocument/references",
                        R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                            position(line, start.require("character").as_uint32()) +
                            R"(,"context":{"includeDeclaration":false}})");
            const auto count = uses.result().elements().size();
            out[line] = lens.require("command").require("title").as_string();
            EXPECT_EQ(out[line],
                      std::to_string(count) + (count == 1 ? " reference" : " references"))
                << path << ':' << line + 1;
        }
        return out;
    }
};

TEST_F(LspCodeLens, CountsWhatReferencesLists) {
    // `far.Crane` in the function that makes a `Crane` is of another package.
    EXPECT_EQ(titles("berth/crane.go"),
              (std::map<std::uint32_t, std::string>{
                  {2, "4 references"}, {4, "1 reference"}, {6, "1 reference"}}));
    EXPECT_EQ(titles("cove/till.py").size(), 3U);
    // An import that takes the name from a module nobody has, beside a use that is proven.
    EXPECT_EQ(titles("quay.ts").size(), 2U);
}

TEST_F(LspCodeLens, CountsWhatIsTypedAndNotSaved) {
    edit("berth/crane.go", "func Name",
         "func typed(c *Crane) string { return c.Name() }\n\nfunc Name");
    EXPECT_EQ(
        titles("berth/crane.go"),
        (std::map<std::uint32_t, std::string>{
            {2, "5 references"}, {4, "2 references"}, {6, "0 references"}, {8, "1 reference"}}));
    edit("berth/use.go", " + Name()", "");
    EXPECT_EQ(titles("berth/crane.go").at(8), "0 references");
    create("cove/new.py",
           "from cove.till import Till, dock\n\n\ndef late():\n    return dock(Till())\n"
           "\n\nlate()\n");
    EXPECT_EQ(titles("cove/new.py"), (std::map<std::uint32_t, std::string>{{3, "1 reference"}}));
    EXPECT_EQ(titles("cove/till.py").at(5), "2 references");
}

} // namespace
} // namespace ulsp::test
