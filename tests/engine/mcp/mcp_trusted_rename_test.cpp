// What a rename asks of a use that is proven as long as nobody gives the object another `gate`, by
// an index that a cache kept: whoever writes one may have come, or gone, while nobody looked.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

const std::string kStranger = "def fake(box, gate):\n    box.gate = gate\n";
const std::string kNobody = "LIMIT = 3\n";

class EngineMcpTrustedRename : public ulsp::test::McpFixture {
protected:
    /// `Gate.shut` renamed by a server that opens what `ulsp init` kept of the repository, in which
    /// pkg/fakes.py was `before` and is `now`.
    ToolCall renamed(const std::string& before, const std::string& now) {
        spit(repo() / "pkg/boxes.py",
             "class Gate:\n    def shut(self):\n        return 1\n\n\n"
             "class Box:\n    def __init__(self):\n        self.gate = Gate()\n\n"
             "    def use(self):\n        self.gate.shut()\n");
        spit(repo() / "pkg/fakes.py", before);
        const auto kept = run({"init", "--no-marker"});
        EXPECT_EQ(kept.exit, ulsp::cli::Exit::ok) << kept.err;
        spit(repo() / "pkg/fakes.py", now);
        start(false);
        warm();
        return call("rename", R"({"handle":"Gate.shut","new_name":"bolt","apply":true})");
    }

    static void refused(const ToolCall& r) {
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("- pkg/boxes.py:11  self.gate.shut()\n"), std::string::npos)
            << r.text;
    }
};

TEST_F(EngineMcpTrustedRename, IsRefusedByWhatTheCacheKept) {
    refused(renamed(kStranger, kStranger));
}

TEST_F(EngineMcpTrustedRename, IsRefusedForAWriteThatCameWhileNoDaemonRan) {
    refused(renamed(kNobody, kStranger));
}

TEST_F(EngineMcpTrustedRename, IsWrittenOnceTheWriteIsGone) {
    const auto r = renamed(kStranger, kNobody);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
}

} // namespace
