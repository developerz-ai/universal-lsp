// What a rename leaves because the value is of another type, as far as is written, or because a
// function is no member: where nothing proves it the answer says which lines those are. They stop
// nothing, but for those where the code around says that the value may be of the type after all.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ulsp::test {
namespace {

constexpr const char* kLeft = "left as they are, for what the name is read of there is taken to be "
                              "something else, and nothing proves it";

class EngineMcpPresumed : public McpFixture {
protected:
    std::string renamed(const std::string& handle, const std::string& more = "") {
        return call("rename",
                    R"({"handle":")" + handle + R"(","new_name":"lock","apply":true)" + more + "}")
            .text;
    }

    /// It is refused, `lines` of `path` are asked about, and the file is as it was.
    void asked(const std::string& handle, const std::string& path, const std::vector<int>& lines) {
        const auto was = slurp(repo() / path);
        const auto r = renamed(handle);
        EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
        for (const int line : lines) {
            EXPECT_NE(r.find("- " + path + ":" + std::to_string(line) + "  "), std::string::npos)
                << line << '\n'
                << r;
        }
        EXPECT_EQ(slurp(repo() / path), was);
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
    asked("Till.shut", "Till.kt", {5});
    const auto cut = call("edit_symbol", R"({"handle":"Till.shut","op":"delete","apply":true})");
    EXPECT_TRUE(cut.text.starts_with("status: refused\n")) << cut.text;
    EXPECT_NE(cut.text.find("- Till.kt:5  "), std::string::npos) << cut.text;
    const auto done = renamed("Till.shut", R"(,"keep":["Till.kt:5"])");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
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
    asked("Till.shut", "till.py", {12, 14});
    const auto done = renamed("Till.shut", R"(,"allow_heuristic":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(slurp(repo() / "till.py")
                  .find("        n.lock()\n    assert isinstance(n, Till)\n    n.lock()\n"),
              std::string::npos);
}

// Counter-example: the function says nothing of a till, and the type of its value has no `shut`.
TEST_F(EngineMcpPresumed, AValueThatNobodyChecksIsTold) {
    spit(repo() / "till.py",
         "class Till:\n    def shut(self):\n        return 1\n\n    def own(self):\n        return "
         "3\n" +
             many("\n\nclass Box", ":\n    def shut(self):\n        return 2\n"));
    spit(repo() / "door.py", "class Named:\n    pass\n\n\ndef a(n: Named):\n    n.shut()\n");
    start();
    const std::string told = std::string(kLeft) + " (1):\n- door.py: 6\n";
    const auto cut = call("edit_symbol", R"({"handle":"till.py:Till.shut","op":"delete"})").text;
    EXPECT_NE(cut.find(told), std::string::npos) << cut;
    const auto done = renamed("till.py:Till.shut");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find(told), std::string::npos) << done;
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

// `{ ...schemas }` has every function of the module, and `api.xor` is one of them, though so many
// classes have a method of the name that no edge guesses it. What another file calls is told.
TEST_F(EngineMcpPresumed, AModuleSpreadIntoAnObject) {
    spit(repo() / "schemas.ts", "export function xor(a: number) { return a; }\n");
    spit(repo() / "boxes.ts", many("export class Box", " {\n  xor() { return 2; }\n}\n"));
    spit(repo() / "far.ts", "export function far(api) {\n  return api.xor(1);\n}\n");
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
    asked("schemas.ts:xor", "use.ts", {7});
    const auto done = renamed("schemas.ts:xor", R"(,"keep":["use.ts:7"])");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find(std::string(kLeft) + " (1):\n- far.ts: 2\n"), std::string::npos) << done;
}

// One of two that a condition picks, before the `:` that a key or a type has too.
TEST_F(EngineMcpPresumed, AModuleThatAConditionPicks) {
    spit(repo() / "till.ts", "export function open() { return 1; }\n");
    spit(repo() / "other.ts", "export function open() { return 2; }\n");
    spit(repo() / "use.ts", R"(import * as till from "./till";
import * as other from "./other";
export function go(ready: boolean) {
  const api = ready ? till : other;
  return api.open();
}
)");
    start();
    asked("till.ts:open", "use.ts", {5});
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
    asked("app/till.py:shut", "use.py", {14});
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
