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
        spit(repo() / "pkg/fences.py", "class Fence:\n    def shut(self):\n        return 2\n");
        LspNavigation::SetUp();
    }

    /// Of the `shut` in line 2 of `path`.
    Reply rename(const std::string& path) {
        const auto here = uri(path);
        open(here, slurp(repo() / path), "python");
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + here +
                                                  R"("},"position":)" + position(1, 8) +
                                                  R"(,"newName":"bolt"})");
    }

    std::string boxes_ = "class Gate:\n    def shut(self):\n        return 1\n\n\n"
                         "class Box:\n    def __init__(self):\n        self.gate = Gate()\n\n"
                         "    def use(self):\n        self.gate.shut()\n";
};

TEST_F(LspTrustedRename, IsRefusedWithThePlace) {
    for (const std::string path : {"pkg/boxes.py", "pkg/fences.py"}) {
        const auto refused = rename(path);
        EXPECT_NE(refused.error(), 0) << path;
        EXPECT_NE(std::string(refused.message()).find("pkg/boxes.py:11"), std::string::npos)
            << path << ": " << refused.message();
    }
}

} // namespace
} // namespace ulsp::test
