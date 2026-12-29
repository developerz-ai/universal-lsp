// A function that calls a method may call another of its name beside it. The call hierarchy says
// where the method itself is called, in a file on disk and in one that an editor shows, and a
// rename writes that alone.
#include "lsp_navigation_fixture.hpp"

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
        const auto edits = renamed.result().require("changes").require(use).elements();
        ASSERT_EQ(edits.size(), 1U) << dump(renamed);
        EXPECT_EQ(edits.at(0).require("range").require("start").require("line").as_uint32(), 1U);
    }
}

} // namespace
} // namespace ulsp::test
