// A file that an editor has and the disk has not, `:e new.ts`: it calls and is called, imports and
// is imported, and what it says of a value is as good as what an indexed file says.
#include "lsp_unsaved_fixture.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class LspNeverSaved : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/a.ts", "export function total(x: number) { return x; }\n"
                           "export class Till { run() { return 1; } }\n"},
              {"bay/b.ts", "export class Till { run() { return 2; } }\n"},
              {"cove/__init__.py", ""},
              {"cove/a.py", "class Till:\n    def run(self):\n        return 1\n\n\n"
                            "def dock():\n    return 1\n"},
              {"cove/b.py", "class Till:\n    def run(self):\n        return 2\n"}});
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }

    /// The line of each link and the file it goes to.
    std::vector<std::pair<std::uint32_t, std::string>> links(const std::string& path) {
        const Reply r = request("textDocument/documentLink",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("}})");
        std::vector<std::pair<std::uint32_t, std::string>> out;
        for (const auto& link : r.result().elements()) {
            out.emplace_back(link.require("range").require("start").require("line").as_uint32(),
                             relative(link.require("target").as_string()));
        }
        return out;
    }
};

using Links = std::vector<std::pair<std::uint32_t, std::string>>;

TEST_F(LspNeverSaved, ItCallsWhatAnIndexedFileHas) {
    create("bay/new.ts", "import { total } from './a';\n"
                         "export function late() { return total(2); }\ntotal(3);\n");
    EXPECT_EQ(callers(spot("bay/a.ts", "total")),
              (Places{{"bay/new.ts", 0, 0}, spot("bay/new.ts", "late")}));
}

TEST_F(LspNeverSaved, ItIsCalledByAnotherThatIsNotSavedEither) {
    create("bay/more.ts", "export function brisk() { return 1; }\n");
    create("bay/most.ts", "import { brisk } from './more';\n"
                          "export function deep() { return brisk(); }\n");
    EXPECT_EQ(jump(spot("bay/most.ts", "brisk", 1)), Places{spot("bay/more.ts", "brisk")});
    EXPECT_EQ(callers(spot("bay/more.ts", "brisk")), Places{spot("bay/most.ts", "deep")});
    EXPECT_EQ(renamed(spot("bay/more.ts", "brisk() {")), all_of("brisk"))
        << refusal(spot("bay/more.ts", "brisk"));
}

TEST_F(LspNeverSaved, ItsImportsAreLinks) {
    create("bay/more.ts", "export function brisk() { return 1; }\n");
    create("bay/new.ts", "import { total } from './a';\nimport { brisk } from './more';\n"
                         "import { gone } from './gone';\n");
    EXPECT_EQ(links("bay/new.ts"), (Links{{0, "bay/a.ts"}, {1, "bay/more.ts"}}));
    create("cove/new.py", "from cove.a import dock\nfrom . import b\n");
    EXPECT_EQ(links("cove/new.py"), (Links{{0, "cove/a.py"}, {1, "cove/b.py"}}));
}

// The file imports a `Till` of its own accord, and means the other by `shop.Till`.
TEST_F(LspNeverSaved, ATypeOfAModuleIsNotTheOneThatIsImportedByItsName) {
    create("bay/new.ts", "import { Till } from './b';\nimport * as shop from './a';\n"
                         "export const till = new Till();\n"
                         "export function go(g: shop.Till) { return g.run(); }\n"
                         "export function own(g: Till) { return g.run(); }\n");
    EXPECT_EQ(jump(spot("bay/new.ts", "run")), Places{spot("bay/a.ts", "run")});
    EXPECT_EQ(jump(spot("bay/new.ts", "run", 1)), Places{spot("bay/b.ts", "run")});
    create("cove/new.py", "import cove.a as shop\nfrom cove.b import Till\n\n\n"
                          "def go(g: shop.Till):\n    return g.run()\n\n\n"
                          "def own(g: Till):\n    return g.run()\n");
    EXPECT_EQ(jump(spot("cove/new.py", "run")), Places{spot("cove/a.py", "run")});
    EXPECT_EQ(jump(spot("cove/new.py", "run", 1)), Places{spot("cove/b.py", "run")});
}

} // namespace
} // namespace ulsp::test
