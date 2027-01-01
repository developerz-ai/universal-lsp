// A method that overrides another has two kinds of callers: those that name it, and those
// that name the one it overrides. Every answer about who depends on it knows of both, and
// one about the overridden method of what overrides it.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

class EngineMcpOverrides : public ulsp::test::McpFixture {
protected:
    /// `drive` calls `step` on a Port, `solo` on a Fake; nothing calls Quiet's, and what
    /// Listener's overrides is not here.
    void SetUp() override {
        spit(repo() / "src/port.ts",
             "export interface Port {\n  step(): void;\n  halt(): void;\n}\n");
        spit(repo() / "src/fake.ts", "import { Port } from './port';\n"
                                     "export class Fake implements Port {\n"
                                     "  step() {}\n  halt() {}\n}\n"
                                     "export function solo(f: Fake) {\n  f.step();\n}\n");
        spit(repo() / "src/drive.ts", "import { Port } from './port';\n"
                                      "export function drive(p: Port) {\n  p.step();\n}\n");
        spit(repo() / "src/drive.test.ts", "import { drive } from './drive';\n"
                                           "test('drives', () => {\n  drive(null);\n});\n");
        spit(repo() / "cpp/shape.cpp", "struct Shape {\n  virtual void draw();\n};\n"
                                       "struct Square : Shape {\n  void draw() override;\n};\n"
                                       "void paint(Shape &s) {\n  s.draw();\n}\n");
        spit(repo() / "go.mod", "module m\n");
        spit(repo() / "move/mover.go",
             "package move\n\ntype Mover interface {\n\tMove(n int)\n}\n");
        spit(repo() / "move/robot.go", "package move\n\ntype Robot struct{}\n\n"
                                       "func (r *Robot) Move(by int) {}\n\n"
                                       "func (r *Robot) Rest() {}\n");
        spit(repo() / "jvm/Listener.java",
             "package jvm;\n\nimport org.other.Source;\n\nclass Listener implements Source {\n"
             "  @Override public void heard() {}\n  public void spare() {}\n"
             "  private void own() {}\n  static void shared() {}\n}\n");
        start();
    }
};

TEST_F(EngineMcpOverrides, RelationsShowsBothDirections) {
    const auto of_port = call("relations", R"({"handle":"Port.step","direction":"overrides"})");
    EXPECT_TRUE(has(of_port, "summary: 1 overrides within 1 hop (1 certain, 0 uncertain)"))
        << of_port.text;
    EXPECT_TRUE(has(of_port, "src/fake.ts\n  1 overridden_by  ")) << of_port.text;
    const auto of_fake = call("relations", R"({"handle":"Fake.step","direction":"overrides"})");
    EXPECT_TRUE(has(of_fake, "src/port.ts\n  1 overrides  ")) << of_fake.text;
}

TEST_F(EngineMcpOverrides, ImpactOfTheInterfaceReachesWhatImplementsIt) {
    const auto r = call("impact", R"({"handles":["Port.step"]})");
    EXPECT_TRUE(has(r, "  1 overrides  ")) << r.text;
    EXPECT_TRUE(has(r, "Fake.step")) << r.text;
    EXPECT_TRUE(has(r, "solo")) << "who calls the implementation\n" << r.text;
    EXPECT_TRUE(has(r, "drive")) << r.text;
    EXPECT_FALSE(has(r, "uncertain not followed")) << "drive is certain already\n" << r.text;
}

TEST_F(EngineMcpOverrides, ImpactOfAnOverrideSaysWhoMayReachIt) {
    const auto r = call("impact", R"({"handles":["Fake.step"]})");
    EXPECT_TRUE(has(r, "  overrides ")) << r.text;
    EXPECT_TRUE(has(r, "src/port.ts:2): a call of that may run this one\n")) << r.text;
    EXPECT_TRUE(has(r, "dependents (1 certain, +1 uncertain not followed")) << r.text;
    const auto wide = call("impact", R"({"handles":["Fake.step"],"allow_heuristic":true})");
    EXPECT_TRUE(has(wide, "drive")) << wide.text;
    EXPECT_TRUE(has(wide, "- src/drive.test.ts")) << wide.text;
}

// The virtual call names Shape's: "none found" would send somebody to delete Square's. Its
// caller is listed, marked, and once: the line on what no edge explains is not about it.
TEST_F(EngineMcpOverrides, AZeroOfAnOverrideNamesTheCallersOfItsBase) {
    const auto r = call("relations", R"({"handle":"Square::draw"})");
    EXPECT_TRUE(has(r, "summary: 0 callers proven within 1 hop (+1 uncertain)")) << r.text;
    EXPECT_TRUE(has(r, "  1 calls  function paint (cpp/shape.cpp:7)")) << r.text;
    EXPECT_FALSE(has(r, "none found")) << r.text;
    EXPECT_TRUE(has(r, "1 user of ")) << r.text;
    EXPECT_TRUE(has(r, "cpp/shape.cpp:2), which it overrides, may call it\n"
                       "unexplained: no other use found in the indexed files of cpp\n"))
        << r.text;
    for (const auto& tool : {"symbol", "impact"}) {
        const auto one =
            call(tool, std::string(tool) == "symbol" ? R"({"handle":"Square::draw"})"
                                                     : R"({"handles":["Square::draw"]})");
        EXPECT_TRUE(has(one, "uncertain (1, none proven; 1 user of ")) << one.text;
        EXPECT_TRUE(has(one, "unexplained: no other use found in the indexed files of cpp\n"))
            << one.text;
    }
    const auto open = call("explore", R"({"query":"Square::draw"})");
    EXPECT_TRUE(has(open, "1 caller in `cpp/shape.cpp` (1 uncertain; 1 user of ")) << open.text;
    const auto wide = call("relations", R"({"handle":"Square::draw","allow_heuristic":true})");
    EXPECT_TRUE(has(wide, "paint")) << wide.text;
    const auto unseen = call("relations", R"({"handle":"Listener.heard"})");
    EXPECT_FALSE(has(unseen, "none found")) << unseen.text;
    EXPECT_TRUE(has(unseen, "it overrides a method that is not indexed")) << unseen.text;
}

class EngineMcpMixins : public ulsp::test::McpFixture {};

// Neither class of the two names the other: `Exact`, which has both, runs Loud's for Lookup's.
TEST_F(EngineMcpMixins, AMethodOfAMixinNamesTheCallersOfTheOneItRunsInsteadOf) {
    spit(repo() / "py/base.py", "class Root:\n    def run(self):\n        return self.prepare()\n\n"
                                "    def prepare(self):\n        return 1\n\n\n"
                                "class Lookup(Root):\n    pass\n");
    spit(repo() / "py/loud.py", "class Loud:\n    def prepare(self):\n        return 2\n\n"
                                "    def rest(self):\n        return 3\n\n\n"
                                "class Alone:\n    def prepare(self):\n        return 4\n");
    spit(repo() / "py/exact.py", "from py.base import Lookup\nfrom py.loud import Loud\n\n\n"
                                 "class Louder(Loud):\n    pass\n\n\n"
                                 "class Exact(Louder, Lookup):\n    pass\n");
    start();
    const auto r = call("relations", R"({"handle":"Loud.prepare"})");
    EXPECT_FALSE(has(r, "none found")) << r.text;
    EXPECT_TRUE(has(r, "1 user of Root.prepare (py/base.py:5), which it overrides, may call it"))
        << r.text;
    EXPECT_FALSE(has(call("relations", R"({"handle":"Alone.prepare"})"), "which it overrides"));
    const auto unused = call("map", R"({"mode":"unreferenced","focus":["py/"]})");
    EXPECT_FALSE(has(unused, "Loud.prepare")) << unused.text;
    EXPECT_TRUE(has(unused, "Loud.rest")) << unused.text;
}

TEST_F(EngineMcpMixins, APhpTraitWithTooManyUsersReportsTheRelationshipLimit) {
    ulsp::test::fs::remove_all(repo());
    spit(repo() / "php/Soft.php", "<?php\ntrait Soft { function perform() {} }\n");
    spit(repo() / "php/Model.php", "<?php\nclass Model {\n  function perform() {}\n"
                                   "  function run() { $this->perform(); }\n}\n");
    std::string users = "<?php\n";
    for (int i = 0; i < 257; ++i) {
        users += "class User" + std::to_string(i) + " extends Model { use Soft; }\n";
    }
    spit(repo() / "php/Users.php", users);
    start();

    const auto r = call("relations", R"({"handle":"Soft::perform"})");
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_TRUE(has(r, "unexplained: unknown,")) << r.text;
    EXPECT_TRUE(has(r, "the override relationship search did not finish")) << r.text;
    EXPECT_FALSE(has(r, "the deadline stopped the search")) << r.text;
    EXPECT_FALSE(has(r, "was not read")) << r.text;
    EXPECT_FALSE(has(r, "were not read")) << r.text;
    EXPECT_FALSE(has(r, "user of ")) << r.text;
    EXPECT_FALSE(has(r, "which it overrides, may call it")) << r.text;
    EXPECT_FALSE(has(r, "none found in the indexed files")) << r.text;
}

TEST_F(EngineMcpMixins, CompetingKotlinExpectsStayHeuristic) {
    const std::string a = "src/commonMain/kotlin/A.kt";
    const std::string b = "src/commonMain/kotlin/B.kt";
    const std::string actual = "src/jvmMain/kotlin/Actual.kt";
    ulsp::test::fs::remove_all(repo());
    for (const auto& expect : {a, b}) {
        spit(repo() / expect, "package shop\nexpect class Clock { fun now(): Int }\n");
    }
    spit(repo() / actual, "package shop\nactual class Clock { actual fun now(): Int = 0 }\n");
    start();

    const auto subject = actual + ":Clock.now";
    const auto strict =
        call("relations", R"({"handle":")" + subject + R"(","direction":"overrides"})");
    ASSERT_FALSE(strict.is_error) << strict.text;
    EXPECT_TRUE(has(strict, "within 1 hop (0 certain, 2 uncertain)")) << strict.text;
    const auto wide = call("relations", R"({"handle":")" + subject +
                                            R"(","direction":"overrides","allow_heuristic":true})");
    ASSERT_FALSE(wide.is_error) << wide.text;
    EXPECT_TRUE(has(wide, "within 1 hop (0 certain, 2 uncertain)")) << wide.text;
    EXPECT_TRUE(has(wide, a + "\n  1 overrides  ")) << wide.text;
    EXPECT_TRUE(has(wide, b + "\n  1 overrides  ")) << wide.text;
    EXPECT_TRUE(has(wide, "(any of its 2)")) << wide.text;
    const auto impact = call("impact", R"({"handles":[")" + subject + R"("]})");
    ASSERT_FALSE(impact.is_error) << impact.text;
    EXPECT_FALSE(has(impact, "  overrides ")) << impact.text;
}

// Nobody calls `halt` on either: that zero is one, whatever overrides what.
TEST_F(EngineMcpOverrides, ABaseNobodyCallsAddsNobody) {
    const auto r = call("relations", R"({"handle":"Fake.halt"})");
    EXPECT_TRUE(has(r, "summary: 0 callers proven within 1 hop\n")) << r.text;
    EXPECT_FALSE(has(r, "which it overrides, may call it")) << r.text;
}

// The edge says what the other one is, whichever is asked about: no use is left to explain.
TEST_F(EngineMcpOverrides, AProvenOverrideIsNoUnexplainedUse) {
    for (const std::string handle : {"Port.halt", "Fake.halt", "Mover.Move", "Robot.Move"}) {
        const auto r = call("relations", R"({"handle":")" + handle + R"("})");
        EXPECT_TRUE(has(r, "unexplained: none found in the indexed files of ")) << r.text;
    }
}

// One of the family renamed alone does not compile, or runs the wrong one. In Go no word links
// the two: the edge is what tells.
TEST_F(EngineMcpOverrides, TheFamilyIsRenamedTogether) {
    struct Case {
        std::string handle;
        std::string now;
        std::vector<std::pair<std::string, std::vector<std::string>>> files; // what each has then
    };

    const std::vector<Case> cases{
        {"Port.step",
         "walk",
         {{"src/port.ts", {"  walk(): void;"}},
          {"src/fake.ts", {"  walk() {}", "f.walk();"}},
          {"src/drive.ts", {"p.walk();"}}}},
        {"Square::draw",
         "show",
         {{"cpp/shape.cpp", {"virtual void show();", "void show() override;", "s.show();"}}}},
        {"Robot.Move",
         "Go",
         {{"move/mover.go", {"\tGo(n int)"}},
          {"move/robot.go", {"func (r *Robot) Go(by int) {}"}}}},
    };
    for (const Case& c : cases) {
        const std::string of = R"({"handle":")" + c.handle + R"(","new_name":")" + c.now + '"';
        const auto preview = call("rename", of + "}");
        EXPECT_TRUE(has(preview, "status: preview")) << preview.text;
        EXPECT_TRUE(has(preview, "renamed with it, one overrides the other (1):\n- method "))
            << preview.text;
        const auto done = call("rename", of + R"(,"apply":true})");
        EXPECT_TRUE(has(done, "status: applied")) << c.handle << "\n" << done.text;
        for (const auto& [path, texts] : c.files) {
            const auto now = slurp(repo() / path);
            for (const auto& text : texts) {
                EXPECT_NE(now.find(text), std::string::npos) << path << "\n" << now;
            }
        }
    }
}

// A body that is gone leaves what overrides it, and what it overrides, without one.
TEST_F(EngineMcpOverrides, ADeleteOfOneOfTheFamilyIsRefused) {
    for (const auto& [handle, other] :
         {std::pair<std::string, std::string>{"Port.step",
                                              "src/fake.ts:3  step() {}  (overrides it)"},
          {"Fake.step", "src/port.ts:2  step(): void;  (it overrides this)"},
          {"Shape::draw", "cpp/shape.cpp:5  void draw() override;  (overrides it)"},
          {"Square::draw", "cpp/shape.cpp:2  virtual void draw();  (it overrides this)"},
          {"Mover.Move", "move/robot.go:5  func (r *Robot) Move(by int) {}  (overrides it)"},
          {"Robot.Move", "move/mover.go:4  Move(n int)  (it overrides this)"}}) {
        const auto r =
            call("edit_symbol", R"({"handle":")" + handle + R"(","op":"delete","apply":true})");
        EXPECT_TRUE(has(r, "status: refused")) << r.text;
        EXPECT_TRUE(has(r, other)) << r.text;
    }
}

// What is not here calls the method by the name it has there.
TEST_F(EngineMcpOverrides, ABaseThatIsNotIndexedStopsTheRename) {
    const auto said =
        call("rename", R"({"handle":"Listener.heard","apply":true,"new_name":"told"})");
    EXPECT_TRUE(has(said, "status: refused")) << said.text;
    EXPECT_TRUE(has(said,
                    "`Source`, a base of Listener.heard (jvm/Listener.java:6), is not indexed "
                    "and declares `heard`; nothing was written"))
        << said.text;
    const auto may = call("rename", R"({"handle":"Listener.spare","new_name":"extra"})");
    EXPECT_TRUE(has(may, "is not indexed and may declare `spare`, so apply is refused"))
        << may.text;
    EXPECT_TRUE(has(may, "\nnot indexed, and may declare `spare` (1):\n- `Source`, a base of "
                         "Listener.spare (jvm/Listener.java:"))
        << may.text;
    EXPECT_TRUE(has(may, "Where the base declares no `spare`, allow_heuristic:true renames it\n"))
        << may.text;
    ASSERT_EQ(may.next().size(), 1U) << may.text;
    const auto told = call("rename", may.next().front().arguments);
    EXPECT_TRUE(has(told, "status: preview")) << told.text;
    EXPECT_FALSE(has(told, "apply is refused")) << told.text;
    // What no subclass can answer for is free, and so is what has no base.
    for (const std::string handle : {"Listener.own", "Listener.shared", "Robot.Rest"}) {
        const auto r = call("rename", R"({"handle":")" + handle + R"(","new_name":"idle"})");
        EXPECT_FALSE(has(r, "apply is refused")) << r.text;
    }
}

TEST_F(EngineMcpOverrides, ASaveTakesTheOverrideAway) {
    write_file("src/port.ts", "export interface Port {\n  walk(): void;\n  halt(): void;\n}\n");
    (void)call("settle", R"({"timeout_ms":8000})");
    const auto r = call("relations", R"({"handle":"Fake.step","direction":"overrides"})");
    EXPECT_TRUE(has(r, "summary: 0 overrides")) << r.text;
}

} // namespace
