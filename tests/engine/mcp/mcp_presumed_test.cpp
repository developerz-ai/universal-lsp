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

/// So many classes with a method `shut` that no edge guesses which of them a call means.
std::string many(const std::string& before, const std::string& after) {
    std::string out;
    for (int i = 0; i < 40; ++i) {
        out += before + std::to_string(i) + after;
    }
    return out;
}

// `n.shut()` is the till's behind the check, and the edge says that it may be.
TEST_F(EngineMcpPresumed, AValueFoundToBeOfTheTypeIsAsked) {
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
    spit(repo() / "gate.py", R"(class Named:
    pass


class Gate:
    def bolt(self):
        return 1


def a(n: Named):
    if isinstance(n, Gate):
        n.bolt()
)");
    start();
    const auto kotlin = renamed("Till.shut");
    EXPECT_TRUE(kotlin.starts_with("status: refused\n")) << kotlin;
    EXPECT_NE(kotlin.find("- Till.kt:6  "), std::string::npos) << kotlin;
    EXPECT_EQ(kotlin.find("- Till.kt:9  "), std::string::npos) << kotlin;
    const auto python = renamed("Gate.bolt");
    EXPECT_TRUE(python.starts_with("status: refused\n")) << python;
    EXPECT_NE(python.find("- gate.py:12  "), std::string::npos) << python;
}

TEST_F(EngineMcpPresumed, ANameTooCommonForAGuessKotlin) {
    spit(repo() / "Till.kt", "package shop\ninterface Named\nclass Till { fun shut() = 1 }\n"
                             "fun a(n: Named): Int {\n"
                             "    if (n is Till) return n.shut()\n    return 0\n}\n"
                             "fun c(t: Till) = t.shut()\n" +
                                 many("class Box", " { fun shut() = 2 }\n"));
    start();
    const auto done = renamed("Till.shut");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find(std::string(kLeft) + " (1):\n- Till.kt: 5\n"), std::string::npos) << done;
    const auto now = slurp(repo() / "Till.kt");
    EXPECT_NE(now.find("return n.shut()"), std::string::npos) << now;
    EXPECT_NE(now.find("= t.lock()"), std::string::npos) << now;
}

TEST_F(EngineMcpPresumed, ANameTooCommonForAGuessPython) {
    spit(repo() / "till.py",
         "class Named:\n    pass\n\n\nclass Till:\n    def shut(self):\n        return 1\n\n\n"
         "def a(n: Named):\n    if isinstance(n, Till):\n        n.shut()\n"
         "    assert isinstance(n, Till)\n    n.shut()\n" +
             many("\n\nclass Box", ":\n    def shut(self):\n        return 2\n"));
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
