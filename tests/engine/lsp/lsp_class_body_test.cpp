// What the body of a class of Python binds, as an editor sees it: a method and a class in it are
// names of that body for its own statements, and for every function in it and all other code they
// are reached through the class. The function around `def veer(self)` has none of the two.
#include "lsp_unsaved_fixture.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspClassBody : public LspBuffers {
protected:
    void SetUp() override { show({{"bay/other.py", "def far():\n    return 1\n"}}); }

    /// The places of `name` in the file, by which of them they are.
    Places places(const std::string& name, const std::vector<int>& which) const {
        Places out;
        for (const int nth : which) {
            out.push_back(spot("bay/new.py", name, nth));
        }
        return out;
    }

    /// Each of those is renamed with all of them, and with nothing else.
    void go_together(const std::string& name, const std::vector<int>& which) {
        const auto all = places(name, which);
        for (const auto& from : all) {
            EXPECT_EQ(renamed(from), std::optional(all)) << refusal(from);
        }
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    Places highlighted(const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply r = request("textDocument/documentHighlight", at(uri(path), line, character));
        Places out;
        for (const auto& each : r.result().elements()) {
            const auto start = each.require("range").require("start");
            out.emplace_back(path, start.require("line").as_uint32(),
                             start.require("character").as_uint32());
        }
        std::ranges::sort(out);
        return out;
    }
};

TEST_F(LspClassBody, AMethodIsNotTheFunctionOfItsName) {
    create("bay/new.py", "def veer():\n    return 1\n\n\nclass Quay:\n    def veer(self):\n"
                         "        return veer()\n\n    straight = veer\n\n"
                         "    def go(self):\n        return self.veer()\n");
    EXPECT_EQ(jump(spot("bay/new.py", "veer", 1)), places("veer", {1}));
    go_together("veer", {0, 2});
    go_together("veer", {1, 3, 4});
    EXPECT_EQ(highlighted(spot("bay/new.py", "veer")), places("veer", {0, 2}));
    EXPECT_EQ(highlighted(spot("bay/new.py", "veer", 1)), places("veer", {1, 3, 4}));
}

// `Quay.Lid` is no name of a scope: whoever asks at `Lid()` in the body renames that too.
TEST_F(LspClassBody, AClassInItIsReachedThroughIt) {
    create("bay/new.py", "class Quay:\n    class Lid:\n        pass\n\n    one = Lid()\n\n"
                         "    def go(self):\n        return Quay.Lid()\n\n\nQuay.Lid()\n");
    go_together("Lid", {0, 1, 2, 3});
}

TEST_F(LspClassBody, AVariableOfTheFunctionAroundItIsNoMethod) {
    create("bay/new.py", "def moor():\n    veer = 0\n\n    class Quay:\n"
                         "        def veer(self):\n            return veer\n\n"
                         "        straight = veer\n\n    return veer, Quay\n");
    go_together("veer", {0, 2, 4});
    go_together("veer", {1, 3});
}

// The name of a function stands before its parameters are there.
TEST_F(LspClassBody, AFunctionIsNotItsParameter) {
    create("bay/new.py", "def veer(veer):\n    return veer\n\n\nveer(1)\n");
    EXPECT_EQ(jump(spot("bay/new.py", "veer")), places("veer", {0}));
    go_together("veer", {0, 3});
    go_together("veer", {1, 2});
}

} // namespace
} // namespace ulsp::test
