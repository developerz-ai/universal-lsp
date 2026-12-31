// A function that calls a method may call another of its name beside it. The call hierarchy says
// where the method itself is called, in a file on disk and in one that an editor shows, and a
// rename writes that alone.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class LspSameName : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/till.ts", "export class Till {\n  undock() {}\n}\n"
                                     "export function till(): Till {\n  return new Till();\n}\n");
        spit(repo() / "src/use.ts", "import { till } from './till';\nimport { other } from 'lib';\n"
                                    "export function calls() {\n  till().undock();\n"
                                    "  other().undock();\n}\n");
        spit(repo() / "src/till.rb",
             "module Bank\n  class Till\n    def self.moor\n    end\n  end\nend\n\n"
             "module Shop\n  class Till\n    def self.moor\n    end\n  end\nend\n");
        spit(repo() / "src/use.rb", "def calls\n  Bank::Till.moor\n  Shop::Till.moor\nend\n");
        LspNavigation::SetUp();
        till_ = uri("src/till.ts");
        open(till_, slurp(repo() / "src/till.ts"), "typescript");
    }

    /// The 0-based lines of the one that calls `undock`.
    std::vector<std::uint32_t> lines() {
        const Reply prepared = request("textDocument/prepareCallHierarchy", at(till_, 1, 4));
        rpc::MutDoc d;
        const std::string item = d.write(d.copy(prepared.result().elements().at(0)));
        const Reply incoming = request("callHierarchy/incomingCalls", R"({"item":)" + item + "}");
        EXPECT_EQ(incoming.result().elements().size(), 1U) << dump(incoming);
        std::vector<std::uint32_t> out;
        for (const auto& range :
             incoming.result().elements().at(0).require("fromRanges").elements()) {
            out.push_back(range.require("start").require("line").as_uint32());
        }
        return out;
    }

    std::string till_;
};

TEST_F(LspSameName, IncomingCallsAreWhereItIsProven) {
    EXPECT_EQ(lines(), std::vector<std::uint32_t>{3});
    open(uri("src/use.ts"), slurp(repo() / "src/use.ts"), "typescript");
    EXPECT_EQ(lines(), std::vector<std::uint32_t>{3}) << "a buffer that says what was indexed";
}

// The text of the line says no more than `Till`, which both classes are called.
TEST_F(LspSameName, ARenameWritesTheOneThatIsProven) {
    const auto till = uri("src/till.rb");
    const auto use = uri("src/use.rb");
    open(till, slurp(repo() / "src/till.rb"), "ruby");
    for (const bool shown : {false, true}) {
        if (shown) {
            open(use, slurp(repo() / "src/use.rb"), "ruby");
        }
        const auto renamed = request("textDocument/rename",
                                     R"({"textDocument":{"uri":")" + till + R"("},"position":)" +
                                         position(2, 13) + R"(,"newName":"dock"})");
        ASSERT_EQ(renamed.error(), 0) << renamed.message();
        EXPECT_EQ(changed(renamed), (std::set{till, use}));
        const auto edits = renamed.result().require("changes").require(use).elements();
        ASSERT_EQ(edits.size(), 1U) << dump(renamed);
        EXPECT_EQ(edits.at(0).require("range").require("start").require("line").as_uint32(), 1U);
    }
}

/// A name of a library beside one of the name here: `f()` of an import in a class that has a method
/// `f`, `t.f()` on what nobody indexed.
class LspNameOfAnother : public LspNavigation {
protected:
    void SetUp() override {
        const std::string method = "  dock() { return 1; }\n";
        files_ = {{"far/use.ts", "import { dock } from 'lib';\nexport class Till {\n" + method +
                                     "  run() { return dock(); }\n  own() { return this.dock(); }\n"
                                     "  both() { return dock() + this.dock(); }\n}\n"},
                  {"far/top.ts", "import { lib } from 'lib';\n"
                                 "export function dock() { return 1; }\n"
                                 "export function run() { return lib.dock(); }\n"
                                 "export function both() { return lib.dock() + dock(); }\n"},
                  {"far/use.py", "from lib import dock\n\n\nclass Till:\n    def dock(self):\n"
                                 "        return 1\n\n    def run(self):\n        return dock()\n\n"
                                 "    def both(self):\n        return dock() + self.dock()\n"},
                  {"far/Use.java", "class Use {\n  int dock() { return 1; }\n"
                                   "  int run(Object t) { return t.dock(); }\n"
                                   "  int own() { return dock(); }\n"
                                   "  int both(Object t) { return t.dock() + dock(); }\n}\n"},
                  {"far/till.rs", "pub struct Till { name: String }\nimpl Till {\n"
                                  "    pub fn new() -> Till { Till { name: String::new() } }\n}\n"
                                  "pub fn open() -> Till { Till::new() }\n"},
                  {"far/hand.js", "function moor() { return 1; }\nexports.moor = moor;\n"},
                  {"far/key.js", "exports.berth = () => 1;\nexports.go = () => exports.berth();\n"},
                  {"far/key.lua", "local M = {}\nfunction M.land(n) return n end\n"
                                  "function M.go() return M.land(1) end\nreturn M\n"}};
        for (const auto& [path, text] : files_) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        for (const auto& [path, text] : files_) {
            const auto end = path.substr(path.rfind('.') + 1);
            open(uri(path), text,
                 end == "ts"    ? "typescript"
                 : end == "js"  ? "javascript"
                 : end == "py"  ? "python"
                 : end == "rs"  ? "rust"
                 : end == "lua" ? "lua"
                                : "java");
        }
    }

    std::vector<Loc> definition(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const Reply r = request("textDocument/definition", at(uri(path), line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    /// The lines and columns that a rename from there writes in the file; none where it refuses.
    std::vector<std::pair<std::uint32_t, std::uint32_t>>
    renamed(const std::string& path, std::uint32_t line, std::uint32_t character) {
        const Reply r = request("textDocument/rename",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                                    position(line, character) + R"(,"newName":"fresh"})");
        std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
        if (r.error() == 0) {
            EXPECT_EQ(changed(r), std::set{uri(path)});
            for (const auto& edit : r.result().require("changes").require(uri(path)).elements()) {
                const auto start = edit.require("range").require("start");
                out.emplace_back(start.require("line").as_uint32(),
                                 start.require("character").as_uint32());
            }
        }
        std::ranges::sort(out);
        return out;
    }

    std::map<std::string, std::string> files_;
};

using Places = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

TEST_F(LspNameOfAnother, IsNotTheOneInSight) {
    EXPECT_EQ(definition("far/use.ts", 3, 17), std::vector<Loc>{});
    EXPECT_EQ(definition("far/top.ts", 2, 35), std::vector<Loc>{});
    EXPECT_EQ(definition("far/use.py", 8, 15), std::vector<Loc>{});
    EXPECT_EQ(definition("far/Use.java", 2, 31), std::vector<Loc>{});
}

TEST_F(LspNameOfAnother, IsRenamedNowhere) {
    EXPECT_EQ(renamed("far/use.ts", 3, 17), Places{});
    EXPECT_EQ(renamed("far/top.ts", 2, 35), Places{});
    EXPECT_EQ(renamed("far/use.py", 8, 15), Places{});
    EXPECT_EQ(renamed("far/Use.java", 2, 31), Places{});
}

// The function has an edge to the one here, for the other call in it.
TEST_F(LspNameOfAnother, IsRenamedNowhereBesideAUseOfTheOneHere) {
    EXPECT_EQ(renamed("far/use.ts", 5, 18), Places{});
    EXPECT_EQ(renamed("far/top.ts", 3, 36), Places{});
    EXPECT_EQ(renamed("far/use.py", 11, 15), Places{});
    EXPECT_EQ(renamed("far/Use.java", 4, 32), Places{});
    EXPECT_EQ(renamed("far/till.rs", 2, 48), Places{});
}

TEST_F(LspNameOfAnother, LeavesTheOneHereToItsOwnUses) {
    EXPECT_EQ(definition("far/use.ts", 5, 32), (std::vector<Loc>{{"far/use.ts", 2, 2}}));
    EXPECT_EQ(renamed("far/use.ts", 5, 32), (Places{{2, 2}, {4, 22}, {5, 32}}));
    EXPECT_EQ(renamed("far/top.ts", 3, 45), (Places{{1, 16}, {3, 45}}));
    EXPECT_EQ(renamed("far/use.py", 11, 29), (Places{{4, 8}, {11, 29}}));
    EXPECT_EQ(renamed("far/Use.java", 4, 41), (Places{{1, 6}, {3, 21}, {4, 41}}));
    EXPECT_EQ(renamed("far/till.rs", 4, 30), (Places{{2, 11}, {4, 30}}));
}

// `exports.berth = () => 1` has no other name: who reads the key beside it reads the function.
TEST_F(LspNameOfAnother, IsNotTheKeyThatIsItsDefinition) {
    EXPECT_EQ(renamed("far/key.js", 0, 8), (Places{{0, 8}, {1, 27}}));
    EXPECT_EQ(renamed("far/key.lua", 1, 11), (Places{{1, 11}, {2, 25}}));
    EXPECT_EQ(renamed("far/key.lua", 2, 25), (Places{{1, 11}, {2, 25}}));
}

// `exports.moor` is what other files know it by: it stays, wherever the rename is asked.
TEST_F(LspNameOfAnother, IsNotTheKeyThatHandsItOut) {
    EXPECT_EQ(renamed("far/hand.js", 1, 8), (Places{{0, 9}, {1, 15}}));
}

} // namespace
} // namespace ulsp::test
