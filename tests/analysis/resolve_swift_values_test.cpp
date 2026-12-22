// Swift value types (#394): writing an element of an array or dictionary
// property writes the property, and so does a mutating call on one.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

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

// Swift arrays and dictionaries are values: writing an element writes the
// property, `+=` too, through any depth of subscripts. A local of the name is
// written, no property; a property read in an index is read.
TEST(SwiftValues, ASwiftPropertyIsWrittenThroughASubscript) {
    const auto found = edges(
        {{"a.swift", "struct Order {\n  var lines: [Int] = []\n  var totals: [String: Int] = [:]\n"
                     "  var grid: [[Int]] = []\n  var cube: [[[Int]]] = []\n"
                     "  mutating func add(_ l: Int) {\n    self.lines[0] = l\n"
                     "    self.totals[\"a\", default: 0] += l\n    self.grid[0][1] = l\n"
                     "    self.cube[0][1][2] = l\n  }\n"
                     "  mutating func bare(_ l: Int) {\n    lines[0] = l\n    totals[\"b\"] = l\n"
                     "    grid[0][1] = l\n    cube[0][1][2] = l\n  }\n"
                     "  func local() {\n    var lines = [1]\n    lines[0] = 2\n"
                     "    var cube = [[[1]]]\n    cube[0][0][0] = 2\n  }\n"
                     "  func index() {\n    var copy = [1]\n    copy[self.grid[0][0]] = 1\n  }\n}\n"
                     "final class Box {\n  var order = Order()\n  func go() { self.order.lines[0] "
                     "= 1 }\n}\n"}});
    expect(found, "a.swift:Order.index -reads[resolved]-> a.swift:Order.grid");
    expect_no(found, "a.swift:Order.index -writes");
    for (const std::string method : {"add", "bare"}) {
        for (const std::string member : {"lines", "totals", "grid", "cube"}) {
            expect(found,
                   "a.swift:Order." + method + " -writes[resolved]-> a.swift:Order." + member);
        }
    }
    expect(found, "a.swift:Box.go -writes[resolved]-> a.swift:Order.lines");
    expect_no(found, "a.swift:Order.local -");
}

// A method that changes a value in place (plugin.lua `mutating`), called on a
// property the type engine proves of that type, writes the property.
TEST(SwiftValues, AMutatingCallOnAValueTypedPropertyWritesIt) {
    const auto found =
        edges({{"a.swift",
                "struct Order {\n  var lines: [Int] = []\n  var tags: Set<String> = []\n"
                "  var name: String = \"\"\n  var byId: Dictionary<String, Int> = [:]\n"
                "  var maybe: [Int]? = nil\n  var loose: [String: Int] = [:]\n"
                "  mutating func add(_ l: Int) {\n    self.lines.append(l)\n"
                "    self.tags.insert(\"a\")\n    self.name.append(\"x\")\n"
                "    self.byId.updateValue(1, forKey: \"a\")\n    self.maybe?.removeAll()\n"
                "    self.loose.removeValue(forKey: \"a\")\n  }\n"
                "  func look() -> Bool { self.lines.contains(1) }\n}\n"
                "final class Box {\n  var order = Order()\n  func go() { self.order.lines.sort() "
                "}\n}\n"}});
    for (const std::string member : {"lines", "tags", "name", "byId", "maybe", "loose"}) {
        expect(found, "a.swift:Order.add -writes[resolved]-> a.swift:Order." + member);
    }
    expect(found, "a.swift:Box.go -writes[resolved]-> a.swift:Order.lines");
    expect(found, "a.swift:Order.look -reads[resolved]-> a.swift:Order.lines");
    expect_no(found, "a.swift:Order.look -writes");
}

// A comment between the property and the call or subscript is no part of
// the access: the write, and the class's read, stand as without it.
TEST(SwiftValues, ACommentBeforeTheAccessChangesNothing) {
    const auto found =
        edges({{"a.swift", "final class Cache {\n  subscript(k: String) -> Int {\n"
                           "    get { 0 }\n    set {}\n  }\n}\n"
                           "struct Order {\n  var lines: [Int] = []\n  let cache = Cache()\n"
                           "  mutating func add(_ l: Int) {\n    self.lines /* note */ .append(l)\n"
                           "  }\n  func go() {\n    self.cache /* note */ [\"a\"] = 1\n  }\n}\n"}});
    expect(found, "a.swift:Order.add -writes[resolved]-> a.swift:Order.lines");
    expect(found, "a.swift:Order.go -reads[resolved]-> a.swift:Order.cache");
    expect_no(found, "a.swift:Order.go -writes");
}

// `[Int]` is Swift's array whatever the file declares, but the type engine
// names it `Array` as it does a class `Array` of the file: which one a
// property holds is not proven, so neither rule changes what its access is.
// A subscript set stays a write, a mutating call's receiver a read.
TEST(SwiftValues, AFileClassNamedLikeAValueTypeProvesNothing) {
    const auto found = edges({{"a.swift", "final class Array {}\n"
                                          "struct Order {\n  var lines: [Int] = []\n"
                                          "  mutating func set() {\n    self.lines[0] = 1\n  }\n"
                                          "  mutating func add() {\n    self.lines.append(1)\n"
                                          "  }\n}\n"}});
    expect(found, "a.swift:Order.set -writes[resolved]-> a.swift:Order.lines");
    expect(found, "a.swift:Order.add -reads[resolved]-> a.swift:Order.lines");
    expect_no(found, "a.swift:Order.add -writes");
}

// Unproven, a read stays a read: a copy in a variable, a method of a class, a
// name no `mutating` row lists.
TEST(SwiftValues, AnUnprovenCallLeavesTheRead) {
    const auto found =
        edges({{"a.swift", "final class Log { func append(_ s: String) {} }\n"
                           "struct Holder {\n  var lines: [Int] = []\n  var log = Log()\n"
                           "  mutating func go() {\n    var copy = self.lines\n    copy.append(1)\n"
                           "    self.log.append(\"a\")\n"
                           "    _ = self.lines.filter { $0 > 1 }\n  }\n}\n"}});
    for (const std::string member : {"lines", "log"}) {
        expect(found, "a.swift:Holder.go -reads[resolved]-> a.swift:Holder." + member);
    }
    expect_no(found, "a.swift:Holder.go -writes");
}

// A call between the property and the subscript set hands back another value:
// `self.factories[0]()[0] = 1` sets an element of what the closure returns, so
// `factories` is read, not written, by index or by key. Without `self.` it is
// no write either; a bare name is no read in Swift's queries (tags.scm), so
// nothing stands there.
TEST(SwiftValues, ASubscriptSetPastACallReadsTheProperty) {
    const auto found =
        edges({{"a.swift", "final class Cache {\n  subscript(k: String) -> Int {\n"
                           "    get { 0 }\n    set {}\n  }\n  subscript(i: Int) -> Int {\n"
                           "    get { 0 }\n    set {}\n  }\n}\n"
                           "struct Holder {\n  var factories: [() -> Cache] = []\n"
                           "  func index() {\n    self.factories[0]()[0] = 1\n  }\n"
                           "  func key() {\n    self.factories[0]()[\"a\"] = 1\n  }\n"
                           "  func bare() {\n    factories[0]()[0] = 1\n  }\n}\n"}});
    for (const std::string method : {"index", "key"}) {
        expect(found, "a.swift:Holder." + method + " -reads[resolved]-> a.swift:Holder.factories");
    }
    expect_no(found, "-writes");
}

// Known limit (docs/analysis/known-limits.md): a workspace struct's `mutating
// func` is not told from another, so calling one on a property is a read of it.
TEST(SwiftValues, AWorkspaceMutatingMethodIsARead) {
    const auto found =
        edges({{"a.swift", "struct Counter {\n  var n = 0\n  mutating func bump() { n += 1 }\n}\n"
                           "struct Tally {\n  var c = Counter()\n"
                           "  mutating func go() { self.c.bump() }\n}\n"}});
    expect(found, "a.swift:Tally.go -reads[resolved]-> a.swift:Tally.c");
    expect_no(found, "a.swift:Tally.go -writes");
}

// A subscript set on a property the type engine proves of a class this file
// declares runs the class's setter: the property is read, not written.
TEST(SwiftValues, ASubscriptOfAProvenClassIsARead) {
    const auto found = edges({{"a.swift", "final class Cache {\n  subscript(k: String) -> Int {\n"
                                          "    get { 0 }\n    set {}\n  }\n}\n"
                                          "struct Holder {\n  let cache = Cache()\n"
                                          "  var spare: Cache? = nil\n"
                                          "  func go() {\n    self.cache[\"a\"] = 1\n"
                                          "    self.spare?[\"b\"] = 2\n    cache[\"c\"] += 3\n"
                                          "  }\n}\n"}});
    expect(found, "a.swift:Holder.go -reads[resolved]-> a.swift:Holder.cache");
    expect(found, "a.swift:Holder.go -reads[resolved]-> a.swift:Holder.spare");
    expect_no(found, "a.swift:Holder.go -writes");
}

// Known limit (docs/analysis/known-limits.md): a class of another file is no type
// this file's engine can tell from a struct, so a subscript set on it stays a write.
TEST(SwiftValues, ASubscriptOfAnUnprovenTypeIsAWrite) {
    const auto found = edges({{"b.swift", "final class Cache {\n  subscript(k: String) -> Int {\n"
                                          "    get { 0 }\n    set {}\n  }\n}\n"},
                              {"a.swift", "struct Holder {\n  let cache = Cache()\n"
                                          "  func go() { self.cache[\"a\"] = 1 }\n}\n"}});
    expect(found, "a.swift:Holder.go -writes[resolved]-> a.swift:Holder.cache");
}

} // namespace
