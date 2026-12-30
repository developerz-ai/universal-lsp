// What an editor's rename asks of a use that is proven as long as nobody gives the object another
// `gate`: a file writes one, on an object that nobody tells the class of.
#include "lsp_navigation_fixture.hpp"

#include <string>

namespace ulsp::test {
namespace {

class LspTrustedRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/boxes.py", boxes_);
        spit(repo() / "pkg/fakes.py", "def fake(box, gate):\n    box.gate = gate\n");
        spit(repo() / "pkg/fences.py",
             "class Fence:\n    def shut(self, hard=0):\n        return hard\n");
        LspNavigation::SetUp();
    }

    /// Of what stands at `character` in line 2 of `path`: the method, or its parameter.
    Reply rename(const std::string& path, std::uint32_t character) {
        const auto here = uri(path);
        open(here, slurp(repo() / path), "python");
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + here +
                                                  R"("},"position":)" + position(1, character) +
                                                  R"(,"newName":"bolt"})");
    }

    void refuses(const std::string& path, std::uint32_t character) {
        const auto refused = rename(path, character);
        EXPECT_NE(refused.error(), 0) << path;
        EXPECT_NE(std::string(refused.message()).find("pkg/boxes.py:11"), std::string::npos)
            << path << ": " << refused.message();
    }

    std::string boxes_ = "class Gate:\n    def shut(self, hard=0):\n        return hard\n\n\n"
                         "class Box:\n    def __init__(self):\n        self.gate = Gate()\n\n"
                         "    def use(self):\n        self.gate.shut(hard=1)\n";
};

TEST_F(LspTrustedRename, IsRefusedWithThePlace) {
    refuses("pkg/boxes.py", 8);
    refuses("pkg/fences.py", 8);
}

// The label goes with the parameter of whichever `shut` it is.
TEST_F(LspTrustedRename, OfAParameterThatTheCallNames) {
    refuses("pkg/boxes.py", 19);
    refuses("pkg/fences.py", 19);
}

} // namespace
} // namespace ulsp::test
