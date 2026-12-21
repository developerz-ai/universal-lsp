// Java case labels read against the switch selector's Tier 3 type: `case ON:`
// over a selector the type engine proves an enum is that enum's member, however
// the selector is spelled (a `var`, a call, another file's method). An untyped
// selector never certainly binds an enum member.
#include "../project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

// Two enums share every constant name: the name alone decides nothing.
const Files kEnums{{"a/Color.java", "package a;\npublic enum Color { ON, OFF }\n"},
                   {"a/Mode.java", "package a;\npublic enum Mode { ON, OFF }\n"},
                   {"a/Lamp.java", "package a;\npublic class Lamp {\n"
                                   "  public enum State { ON, OFF }\n"
                                   "  public Color color() { return Color.ON; }\n"
                                   "  public State state() { return State.OFF; }\n}\n"}};

Files with(std::string use) {
    auto files = kEnums;
    files.emplace("a/Use.java", std::move(use));
    return files;
}

TEST(TypedCaseLabels, ASelectorTheTypeEngineProvesNamesTheEnumsMember) {
    const auto found = edges(
        with("package a;\nclass Use {\n"
             // A statement over a `var`: only Tier 3 knows what `lamp.color()` gives.
             "  int held(Lamp lamp) { var c = lamp.color(); "
             "switch (c) { case ON: return 1; default: return 0; } }\n"
             // An expression over a call, arrow labels, two in one label.
             "  int called(Lamp lamp) { return switch (lamp.color()) { case ON -> 1; "
             "case OFF -> 2; }; }\n"
             "  int both(Lamp lamp) { return switch (lamp.color()) { case ON, OFF -> 1; }; }\n"
             // A nested enum, declared so.
             "  int nested(Lamp.State s) { return switch (s) { case ON -> 1; default -> 0; }; }\n"
             // Java 21: a qualified label.
             "  int qualified(Lamp lamp) { return switch (lamp.color()) { case Color.OFF -> 1; "
             "default -> 0; }; }\n}\n"));
    expect(found, "a/Use.java:Use.held -reads[resolved]-> a/Color.java:Color.ON");
    expect(found, "a/Use.java:Use.called -reads[resolved]-> a/Color.java:Color.ON");
    expect(found, "a/Use.java:Use.called -reads[resolved]-> a/Color.java:Color.OFF");
    expect(found, "a/Use.java:Use.both -reads[resolved]-> a/Color.java:Color.ON");
    expect(found, "a/Use.java:Use.both -reads[resolved]-> a/Color.java:Color.OFF");
    // Tier 2 reads the nested type's path; Tier 3 carries no nested type's name.
    expect(found, "a/Use.java:Use.nested -reads[heuristic]-> a/Lamp.java:Lamp.State.ON");
    expect(found, "a/Use.java:Use.qualified -reads[resolved]-> a/Color.java:Color.OFF");
    expect_no(found, "-> a/Mode.java");
    expect_no(found, "_candidate");
}

TEST(TypedCaseLabels, ASelectorDeclaredAsTheEnumIsResolvedNotGuessed) {
    // Tier 2 reads the declared type and gives a `heuristic` edge; Tier 3 proves it.
    const auto found = edges(with("package a;\nclass Use {\n  Color own;\n"
                                  "  void param(Mode m) { switch (m) { case ON: break; } }\n"
                                  "  void field() { switch (own) { case OFF -> {} } }\n}\n"));
    expect(found, "a/Use.java:Use.param -reads[resolved]-> a/Mode.java:Mode.ON");
    expect(found, "a/Use.java:Use.field -reads[resolved]-> a/Color.java:Color.OFF");
    expect_no(found, "[heuristic]");
}

TEST(TypedCaseLabels, AnUntypedSelectorNeverCertainlyBindsAnEnumMember) {
    // `other.get()` is another file's unknown; `next()` nothing indexed; a type
    // parameter is no type at all; a raw `Object` takes patterns only.
    const auto found =
        edges(with("package a;\nimport ext.Other;\nclass Use<T> {\n"
                   "  int unknown(Other other) { return switch (other.get()) { case ON -> 1; "
                   "default -> 0; }; }\n"
                   "  void bare() { switch (next()) { case ON: } }\n"
                   "  void param(T t) { switch (t) { case ON: } }\n}\n"));
    for (const std::string from : {"unknown", "bare", "param"}) {
        expect_no(found, "Use." + from + " -reads[");
    }
}

TEST(TypedCaseLabels, AConstantSelectorKeepsItsLabelsConstants) {
    // Over a number or a string the label is the constant in view, never a
    // member of the selector's type: `lamp.count()` is an int, Tier 3 says so.
    const auto found = edges(
        with("package a;\nclass Use {\n  static final int ON = 1;\n"
             "  static final String OFF = \"\";\n"
             "  void number(Counter c) { switch (c.count()) { case ON: break; } }\n"
             "  void text(Counter c) { switch (c.name()) { case OFF -> {} default -> {} } }\n}\n"
             "class Counter { int count() { return 0; } String name() { return \"\"; } }\n"));
    expect_no(found, "Use.number -reads[resolved]-> a/Color.java");
    expect_no(found, "Use.number -reads[resolved]-> a/Mode.java");
    expect_no(found, "Use.text -reads[resolved]-> a/Color.java");
    expect_no(found, "Use.text -reads[resolved]-> a/Mode.java");
}

} // namespace
