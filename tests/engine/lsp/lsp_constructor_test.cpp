// A constructor's uses are written with its class's name: `new Till(3)`. The call
// hierarchy, the references and the lens above it count them as one.
#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

class LspConstructor : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/till.ts", "export class Till {\n"
                                     "  constructor(n: number) {}\n"
                                     "}\n"
                                     "export function openTill(): Till {\n"
                                     "  return new Till(3);\n"
                                     "}\n");
        LspNavigation::SetUp();
        till_ = uri("src/till.ts");
        open(till_, slurp(repo() / "src/till.ts"), "typescript");
    }

    std::string till_;
};

TEST_F(LspConstructor, IncomingCallsAreWhereAnInstanceIsMade) {
    const Reply prepared = request("textDocument/prepareCallHierarchy", at(till_, 1, 4));
    ASSERT_EQ(prepared.result().elements().size(), 1U) << dump(prepared);
    rpc::MutDoc d;
    const std::string item = d.write(d.copy(prepared.result().elements()[0]));
    const Reply incoming = request("callHierarchy/incomingCalls", R"({"item":)" + item + "}");
    ASSERT_EQ(incoming.result().elements().size(), 1U) << dump(incoming);
    const auto call = incoming.result().elements()[0];
    EXPECT_EQ(call.require("from").require("name").as_string(), "openTill");
    ASSERT_FALSE(call.require("fromRanges").elements().empty());
    const auto start = call.require("fromRanges").elements().back().require("start");
    EXPECT_EQ(start.require("line").as_uint32(), 4U);
}

TEST_F(LspConstructor, ReferencesAndTheLensCountWhatMakesAnInstance) {
    const Reply r = request("textDocument/references",
                            R"({"textDocument":{"uri":")" + till_ + R"("},"position":)" +
                                position(1, 4) + R"(,"context":{"includeDeclaration":false}})");
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"src/till.ts", 4, 13}})) << dump(r);
    std::string title;
    for (const auto& lens :
         request("textDocument/codeLens", R"({"textDocument":{"uri":")" + till_ + R"("}})")
             .result()
             .elements()) {
        if (lens.require("range").require("start").require("line").as_uint32() == 1) {
            title = lens.require("command").require("title").as_string();
        }
    }
    EXPECT_EQ(title, "1 reference");
}

/// `: Quay(1)` behind a C++ constructor stands where a field may, and is the base.
class LspInitializer : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/low.cpp", "struct Quay { Quay(int); };\nusing Base = Quay;\n"
                                     "struct Low : Quay { Low() : Base(1) {} };\n"
                                     "struct High : Quay { High() : Quay(1) {} };\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspInitializer, LeadsToTheTypeItNames) {
    const auto low = uri("src/low.cpp");
    open(low, slurp(repo() / "src/low.cpp"), "cpp");
    EXPECT_EQ(locations(request("textDocument/definition", at(low, 2, 28))),
              (std::vector<Loc>{{"src/low.cpp", 1, 6}}));
    EXPECT_EQ(locations(request("textDocument/definition", at(low, 3, 30))),
              (std::vector<Loc>{{"src/low.cpp", 0, 7}}));
}

/// `start()` after `import { openTill as start }` is a reference to `openTill`.
class LspAlias : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/till.ts", "export function openTill() {\n  return 1;\n}\n");
        spit(repo() / "src/desk.ts", "import { openTill as start } from './till';\n"
                                     "export function desk() {\n  return start();\n}\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspAlias, AUseByAnImportsNameIsAReference) {
    const auto till = uri("src/till.ts");
    open(till, slurp(repo() / "src/till.ts"), "typescript");
    const Reply r = request("textDocument/references",
                            R"({"textDocument":{"uri":")" + till + R"("},"position":)" +
                                position(0, 16) + R"(,"context":{"includeDeclaration":false}})");
    const auto found = locations(r);
    EXPECT_NE(std::ranges::find(found, Loc{"src/desk.ts", 2, 9}), found.end()) << dump(r);
}

} // namespace
} // namespace ulsp::test
