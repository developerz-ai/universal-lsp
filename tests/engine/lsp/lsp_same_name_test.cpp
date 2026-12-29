// A function that calls a method may call another of its name beside it. The call hierarchy says
// where the method itself is called, in a file on disk and in one that an editor shows.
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

} // namespace
} // namespace ulsp::test
