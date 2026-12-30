// `impl Till {}` names Till, whatever stands in the block: an editor lists it with the uses of the
// type, asked at the type or there, and renames it.
#include "lsp_navigation_fixture.hpp"

#include <vector>

namespace ulsp::test {
namespace {

class LspBlockHeads : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/lib.rs", lib_);
        spit(repo() / "src/far.rs", far_);
        LspNavigation::SetUp();
        open(uri("src/lib.rs"), lib_, "rust");
    }

    std::string asked(std::uint32_t line, std::uint32_t character, const std::string& more) {
        std::string params = at(uri("src/lib.rs"), line, character);
        params.pop_back();
        return params + "," + more + "}";
    }

    std::string lib_ = "mod far;\npub struct Till { pub sum: usize }\nimpl Till {\n"
                       "    pub fn open(&self) -> usize { self.sum }\n}\n";
    std::string far_ = "use crate::Till;\nimpl Till {\n    fn far(&self) {}\n}\n";
};

TEST_F(LspBlockHeads, AreListedAndRenamedWithTheType) {
    // Nothing else in either file writes the name, and no other edge leads from there to the type.
    const std::vector<Loc> all{
        {"src/far.rs", 0, 11}, {"src/far.rs", 1, 5}, {"src/lib.rs", 1, 11}, {"src/lib.rs", 2, 5}};
    for (const auto& [path, line, character] : all) {
        if (path != "src/lib.rs") {
            continue;
        }
        SCOPED_TRACE(line);
        const auto listed =
            request("textDocument/references",
                    asked(line, character, R"("context":{"includeDeclaration":true})"));
        EXPECT_EQ(locations(listed), all) << dump(listed);
        const auto renamed =
            request("textDocument/rename", asked(line, character, R"("newName":"Drawer")"));
        ASSERT_EQ(renamed.error(), 0) << renamed.message();
        std::vector<Loc> written;
        for (const std::string file : {"src/far.rs", "src/lib.rs"}) {
            const auto edits = renamed.result().require("changes").require(uri(file));
            for (const auto& edit : edits.elements()) {
                const auto from = edit.require("range").require("start");
                written.emplace_back(file, from.require("line").as_uint32(),
                                     from.require("character").as_uint32());
            }
        }
        std::ranges::sort(written);
        EXPECT_EQ(written, all);
    }
}

} // namespace
} // namespace ulsp::test
