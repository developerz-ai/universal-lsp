// What a rename leaves because the value is of another type, as far as is written, or because a
// function is no member: where nothing proves it the answer says which lines those are. They stop
// nothing.
#include "mcp_fixture.hpp"

#include <string>

namespace ulsp::test {
namespace {

constexpr const char* kLeft = "left as they are, for what the name is read of there is taken to be "
                              "something else, and nothing proves it";

class EngineMcpPresumed : public McpFixture {
protected:
    std::string renamed(const std::string& handle) {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":"lock","apply":true})")
            .text;
    }
};

TEST_F(EngineMcpPresumed, AValueFoundToBeOfTheTypeKotlin) {
    spit(repo() / "Till.kt", R"(package shop
interface Named
class Till { fun shut() = 1 }
class Box { fun shut() = 2 }
fun a(n: Named): Int {
    if (n is Till) return n.shut()
    return 0
}
fun b(b: Box) = b.shut()
fun c(t: Till) = t.shut()
)");
    start();
    const auto done = renamed("Till.shut");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find(std::string(kLeft) + " (1):\n- Till.kt: 6\n"), std::string::npos) << done;
    const auto now = slurp(repo() / "Till.kt");
    EXPECT_NE(now.find("return n.shut()"), std::string::npos) << now;
    EXPECT_NE(now.find("= t.lock()"), std::string::npos) << now;
}

TEST_F(EngineMcpPresumed, AValueFoundToBeOfTheTypePython) {
    spit(repo() / "till.py", R"(class Named:
    pass


class Till:
    def shut(self):
        return 1


def a(n: Named):
    if isinstance(n, Till):
        n.shut()
    assert isinstance(n, Till)
    n.shut()
)");
    start();
    const auto done = renamed("Till.shut");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find(std::string(kLeft) + " (2):\n- till.py: 12, 14\n"), std::string::npos)
        << done;
}

// A type that says nothing of the value asks: it is as good as none.
TEST_F(EngineMcpPresumed, AValueOfAnyTypeIsAsked) {
    spit(repo() / "Till.kt", R"(package shop
class Till { fun shut() = 1 }
fun a(o: Any): Int {
    if (o is Till) return o.shut()
    return 0
}
)");
    spit(repo() / "Till.cs", R"(class Box { public int Shut() { return 1; } }
class Uses { int A(dynamic d) { return d.Shut(); } }
)");
    start();
    const auto kotlin = renamed("Till.shut");
    EXPECT_TRUE(kotlin.starts_with("status: refused\n")) << kotlin;
    EXPECT_NE(kotlin.find("- Till.kt:4  "), std::string::npos) << kotlin;
    const auto csharp = renamed("Box.Shut");
    EXPECT_TRUE(csharp.starts_with("status: refused\n")) << csharp;
    EXPECT_NE(csharp.find("- Till.cs:2  "), std::string::npos) << csharp;
}

// `{ ...schemas }` has every function of the module, and `api.xor` is one of them.
TEST_F(EngineMcpPresumed, AModuleSpreadIntoAnObject) {
    spit(repo() / "schemas.ts", "export function xor(a: number) { return a; }\n");
    spit(repo() / "use.ts", R"(import * as schemas from "./schemas";
const api = {
  ...schemas,
  iso: 1,
};
export function run() {
  return api.xor(1);
}
)");
    start();
    const auto done = renamed("schemas.ts:xor");
    const bool asked = done.find("- use.ts:7  ") != std::string::npos;
    const bool left = done.find(std::string(kLeft) + " (1):\n- use.ts: 7\n") != std::string::npos;
    EXPECT_TRUE(asked || left) << done;
}

TEST_F(EngineMcpPresumed, AModuleInAListPython) {
    const std::string use = R"(import app.till as till


class Box:
    def shut(self):
        return 2


ALL = [till]


def go():
    for each in ALL:
        each.shut()
)";
    spit(repo() / "app/till.py", "def shut():\n    return 1\n");
    spit(repo() / "use.py", use);
    start();
    const auto done = renamed("app/till.py:shut");
    const bool asked = done.find("- use.py:14  ") != std::string::npos;
    const bool left = done.find(std::string(kLeft) + " (1):\n- use.py: 14\n") != std::string::npos;
    EXPECT_TRUE(asked || left) << done;
}

// Counter-example: nobody has the module as a value, and a function of it is no member of one.
TEST_F(EngineMcpPresumed, AModuleThatIsNoValueSaysNothing) {
    spit(repo() / "schemas.ts", "export function xor(a: number) { return a; }\n");
    spit(repo() / "use.ts", R"(import * as schemas from "./schemas";
export function run(api: { xor(a: number): number }) {
  schemas.xor(2);
  return api.xor(1);
}
)");
    start();
    const auto done = renamed("schemas.ts:xor");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(done.find(kLeft), std::string::npos) << done;
}

} // namespace
} // namespace ulsp::test
