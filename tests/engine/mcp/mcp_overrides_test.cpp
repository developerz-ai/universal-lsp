// A method that overrides another has two kinds of callers: those that name it, and those
// that name the one it overrides. Every answer about who depends on it knows of both, and
// one about the overridden method of what overrides it.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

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
             "  @Override public void heard() {}\n}\n");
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

// Nobody calls `halt` on either: that zero is one, whatever overrides what.
TEST_F(EngineMcpOverrides, ABaseNobodyCallsAddsNobody) {
    const auto r = call("relations", R"({"handle":"Fake.halt"})");
    EXPECT_TRUE(has(r, "summary: 0 callers proven within 1 hop;")) << r.text;
    EXPECT_FALSE(has(r, "which it overrides, may call it")) << r.text;
}

// One of the family renamed or deleted alone does not compile, or runs the wrong one. In Go
// no word links the two: the edge is what tells.
TEST_F(EngineMcpOverrides, AWriteToOneOfTheFamilyIsRefused) {
    for (const std::string handle :
         {"Port.step", "Fake.step", "Shape::draw", "Square::draw", "Mover.Move", "Robot.Move"}) {
        const std::string of = R"({"handle":")" + handle + R"(","apply":true,)";
        const auto renamed = call("rename", of + R"("new_name":"moved"})");
        EXPECT_TRUE(has(renamed, "status: refused")) << handle << "\n" << renamed.text;
        const auto deleted = call("edit_symbol", of + R"("op":"delete"})");
        EXPECT_TRUE(has(deleted, "status: refused")) << handle << "\n" << deleted.text;
    }
    // Nothing asks for Robot's other method, so that one is free.
    const auto alone = call("rename", R"({"handle":"Robot.Rest","apply":true,"new_name":"Idle"})");
    EXPECT_TRUE(has(alone, "status: applied")) << alone.text;
}

TEST_F(EngineMcpOverrides, ASaveTakesTheOverrideAway) {
    write_file("src/port.ts", "export interface Port {\n  walk(): void;\n  halt(): void;\n}\n");
    (void)call("settle", R"({"timeout_ms":8000})");
    const auto r = call("relations", R"({"handle":"Fake.step","direction":"overrides"})");
    EXPECT_TRUE(has(r, "summary: 0 overrides")) << r.text;
}

} // namespace
