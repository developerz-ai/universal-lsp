// Swift: what a call writes before its arguments is part of the name of what it calls.
// `open(file:)` is not `open(url:)`, whichever is nearer, and of two whose labels one call fits the
// types of the arguments decide, which nobody compares here.
#include "edge_cases.hpp"

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class SwiftLabels : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(SwiftLabels, SayWhichIsMeant) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Without a manifest nothing says that two files are of one module, and a base in another file is
/// no more than a guess.
const std::string kManifest = "let package = Package(name: \"Shop\")\n";

/// `run` calls `call` on itself, in a class `Big` with the methods `own` that is built on `Till`
/// with `base`. In an extension, in another file, it has `shut(late:)`.
EdgeCase on_self(const char* what, const std::string& base, const std::string& own,
                 const std::string& call, const std::string& to, const char* expected) {
    return {what,
            {{"Package.swift", kManifest},
             {"Sources/Shop/Till.swift", "class Till {\n  " + base + "\n}\n"},
             {"Sources/Shop/Big.swift",
              "class Big: Till {\n  " + own + "\n  func run(s: String) { " + call + " }\n}\n"},
             {"Sources/Shop/More.swift", "extension Big { func shut(late n: Int) {} }\n"}},
            "Sources/Shop/Big.swift:Big.run",
            "Sources/Shop/" + to,
            expected};
}

/// The same in no module.
EdgeCase alone(const char* what, const std::string& base, const std::string& own,
               const std::string& call, const std::string& to, const char* expected) {
    return {what,
            {{"Till.swift", "class Till {\n  " + base + "\n}\n"},
             {"Big.swift",
              "class Big: Till {\n  " + own + "\n  func run(s: String) { " + call + " }\n}\n"}},
            "Big.swift:Big.run",
            to,
            expected};
}

const std::string kOwn = "Big.swift:Big.open";
const std::string kInherited = "Till.swift:Till.open";
const std::string kOfFile = "func open(file: String) {}";
const std::string kOfUrl = "func open(url: Int) {}";

INSTANTIATE_TEST_SUITE_P(
    OfAClassAndItsBase, SwiftLabels,
    ::testing::Values(
        on_self("the base has it", kOfFile, kOfUrl, "open(file: s)", kInherited, "certain"),
        on_self("not the own one", kOfFile, kOfUrl, "open(file: s)", kOwn, "none"),
        on_self("on self", kOfFile, kOfUrl, "self.open(file: s)", kInherited, "certain"),
        on_self("the own one", kOfFile, kOfUrl, "self.open(url: 1)", kOwn, "certain"),
        on_self("no label", "func open(_ s: String) {}", kOfUrl, "open(s)", kInherited, "certain"),
        on_self("a label left out for a default", kOfFile,
                "func open(url: Int, twice: Bool = false, then: Int = 1) {}",
                "open(url: 1, then: 2)", kOwn, "certain"),
        on_self("one that is needed", kOfFile, "func open(url: Int, twice: Bool) {}",
                "open(url: 1)", kOwn, "candidate"),
        on_self("one that is needed is left out in front", "func open(b: Int) {}",
                "func open(a: Int, b: Int = 0) {}", "open(b: 1)", kInherited, "certain"),
        on_self("so the own one is not it", "func open(b: Int) {}",
                "func open(a: Int, b: Int = 0) {}", "open(b: 1)", kOwn, "none"),
        on_self("and one behind", "func open(b: Int) {}", "func open(b: Int = 0, a: Int) {}",
                "open(b: 1)", kInherited, "certain"),
        on_self("the one with a default in front", "func open(b: Int) {}",
                "func open(a: Int = 0, b: Int, c: Int = 0) {}", "open(a: 1, b: 1)", kOwn,
                "certain"),
        on_self("a block may be of one behind a default", kOfFile,
                "func open(as r: Row = .one, then: () -> Void) {}", "open { }", kOwn, "certain"),
        on_self("nor of one behind what is needed", "func open(then: () -> Void) {}",
                "func open(n: Int, done: () -> Void = {}) {}", "open { }", kInherited, "certain"),
        on_self("so the own one does not take it", "func open(then: () -> Void) {}",
                "func open(n: Int, done: () -> Void = {}) {}", "open { }", kOwn, "none"),
        on_self("which a call with both means", "func open(then: () -> Void) {}",
                "func open(n: Int, done: () -> Void = {}) {}", "open(n: 1) { }", kOwn, "certain"),
        on_self("in another order", kOfFile, "func open(url: Int, twice: Bool) {}",
                "open(twice: true, url: 1)", kOwn, "candidate"),
        on_self("the same labels of other types", "func open(_ s: String) {}",
                "func open(_ n: Int) {}", "open(s)", kInherited, "candidate"),
        on_self("one of the class, bare", "static func open(_ s: String) {}",
                "func open(_ n: Int) {}", "open(1)", kOwn, "certain"),
        on_self("one of the class, on self", "class func open(_ s: String) {}",
                "func open(_ n: Int) {}", "self.open(1)", kOwn, "certain"),
        on_self("any number", kOfFile, "func open(_ n: Int..., twice: Bool) {}",
                "open(1, 2, 3, twice: true)", kOwn, "certain"),
        on_self("any number, without one that is needed", "func open(_ n: Int...) {}",
                "func open(_ n: Int..., twice: Bool) {}", "open(1, 2)", kInherited, "certain"),
        on_self("and not the one that needs it", "func open(_ n: Int...) {}",
                "func open(_ n: Int..., twice: Bool) {}", "open(1, 2)", kOwn, "none"),
        on_self("any number, and a block that is needed", "func open(_ n: Int...) {}",
                "func open(_ n: Int..., then: () -> Void) {}", "open(1, 2)", kInherited, "certain"),
        on_self("none of two lists", kOfFile, "func open(_ n: Int..., to: Int...) {}", "open()",
                kOwn, "certain"),
        on_self("not called, where no call is one of both", "func open(_ n: Int, _ m: Int) {}",
                "func open(_ n: Int..., twice: Bool) {}", "let f = self.open", kOwn, "certain"),
        on_self("not called, where one is", "func open(_ n: Int, _ m: Int) {}",
                "func open(_ n: Int..., twice: Bool = false) {}", "let f = self.open", kOwn,
                "candidate"),
        on_self("a block behind the call", kOfFile, "func open(url: Int, then: () -> Void) {}",
                "open(url: 1) { }", kOwn, "certain"),
        on_self("a block that is taken for one of what comes back", kOfFile,
                "func open(url: Int, then: () -> Void) {}", "let n = try open(url: 1) { }", kOwn,
                "certain"),
        on_self("a type that is given types", kOfFile, "func open<T>(as t: T.Type) {}",
                "open(as: Row<Int, Till>.self)", kOwn, "certain"),
        // Swift takes `<` to `>` for types where a `.` is behind them, blanks or not.
        on_self("what reads as two comparisons", "func open(_ a: Bool, _ b: Bool) {}",
                "func open(_ n: Int) {}", "open(a < b, c > .zero)", kOwn, "certain"),
        on_self("a block and no parentheses", kOfFile, "func open(then: () -> Void) {}", "open { }",
                kOwn, "certain"),
        on_self("a block where none is taken", "func open(then: () -> Void) {}", "func open() {}",
                "open { }", kInherited, "certain"),
        on_self("a second block has its label", kOfFile,
                "func open(then: () -> Void, failed: () -> Void) {}", "open { } failed: { }", kOwn,
                "certain"),
        on_self("a second block where a number is taken",
                "func open(then: () -> Void, failed: () -> Void) {}",
                "func open(then: () -> Void, failed: Int) {}", "open { } failed: { }", kInherited,
                "certain"),
        on_self("which does not take it", "func open(then: () -> Void, failed: () -> Void) {}",
                "func open(then: () -> Void, failed: Int) {}", "open { } failed: { }", kOwn,
                "none"),
        on_self("named with its labels, not called", kOfFile, "func open(_ n: Int) {}",
                "let f = self.open(file:)", kInherited, "certain"),
        on_self("a label in quotes", "func open(`in` s: String) {}", kOfUrl, "open(in: s)",
                kInherited, "certain"),
        on_self("as many as it has types", kOfFile, "func open<each T>(_ x: repeat each T) {}",
                "open(1, s, 2)", kOwn, "certain"),
        on_self("in an extension of another file", kOfFile, "func shut(now n: Int) {}",
                "shut(late: 1)", "More.swift:Big.shut", "certain"),
        on_self("not the one beside", kOfFile, "func shut(now n: Int) {}", "shut(late: 1)",
                "Big.swift:Big.shut", "none")));

INSTANTIATE_TEST_SUITE_P(
    WhereNoFileSaysItsModule, SwiftLabels,
    ::testing::Values(
        alone("the likely base has the same labels", "func open(_ s: String) {}",
              "func open(_ n: Int) {}", "open(s)", kOwn, "candidate"),
        alone("and may be meant", "func open(_ s: String) {}", "func open(_ n: Int) {}", "open(s)",
              kInherited, "candidate"),
        alone("what the own one overrides is not", "func open(_ n: Int) {}",
              "override func open(_ n: Int) {}", "open(1)", kOwn, "certain"),
        alone("nor what has other labels", kOfFile, kOfUrl, "open(url: 1)", kOwn, "certain"),
        // Known limit: the likely base's is not offered, and the own one stays a guess.
        alone("only the likely base has the label", kOfFile, kOfUrl, "open(file: s)", kOwn,
              "candidate")));

/// `self.open(file:)` in a class that is built on `View` of a library, which may have it.
EdgeCase of_library(const char* what, const std::string& more, const std::string& to,
                    const char* expected) {
    return {what,
            {{"Big.swift", "class Big: View {\n  func open(url: Int) {}\n"
                           "  func run() { self.open(file: 1) }\n}\n"},
             {"More.swift", more + "\n"}},
            "Big.swift:Big.run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(OfAClassOfALibrary, SwiftLabels,
                         ::testing::Values(of_library("the own one is not it", "",
                                                      "Big.swift:Big.open", "candidate"),
                                           of_library("what is added to it may be",
                                                      "extension View { func open(file: Int) {} }",
                                                      "More.swift:View.open", "candidate")));

/// Functions of two files, one module, called in the first.
EdgeCase function(const char* what, const std::string& call, const std::string& to,
                  const char* expected) {
    return {what,
            {{"Package.swift", kManifest},
             {"Sources/Shop/A.swift",
              "func free(a: Int) {}\nfunc free(b: Int) {}\nfunc load(_ n: Int) {}\n"
              "func run(s: String) { " +
                  call + " }\n"},
             {"Sources/Shop/B.swift", "func free(c: Int) {}\nfunc load(_ s: String) {}\n"}},
            "Sources/Shop/A.swift:run",
            "Sources/Shop/" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfFunctions, SwiftLabels,
    ::testing::Values(function("one of two in the file", "free(b: 1)", "A.swift:free", "certain"),
                      function("one of another file", "free(c: 1)", "B.swift:free", "certain"),
                      function("and none of its own", "free(c: 1)", "A.swift:free", "none"),
                      function("none that fits", "free(d: 1)", "A.swift:free", "candidate"),
                      function("the same labels", "load(s)", "A.swift:load", "candidate"),
                      function("in another file", "load(s)", "B.swift:load", "candidate")));

/// Which initializer runs, in a class that has two and is built on one with two.
EdgeCase initializer(const char* what, const std::string& call, const std::string& to,
                     const char* expected) {
    return {what,
            {{"Package.swift", kManifest},
             {"Sources/Shop/Till.swift", "class Till {\n  init(a: Int) {}\n}\n"},
             {"Sources/Shop/More.swift", "extension Till {\n  convenience init(b: Int) {}\n}\n"},
             {"Sources/Shop/Big.swift", "class Big: Till {\n  init(c: Int) { " + call + " }\n}\n"}},
            "Sources/Shop/Big.swift:Big.init",
            "Sources/Shop/" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfInitializers, SwiftLabels,
    ::testing::Values(
        initializer("the base's", "super.init(a: 1)", "Till.swift:Till.init", "certain"),
        initializer("not another's", "super.init(a: 1)", "More.swift:Till.init", "none"),
        initializer("one that is added", "super.init(b: 1)", "More.swift:Till.init", "certain"),
        initializer("by the type", "_ = Till.init(b: 1)", "More.swift:Till.init", "certain")));

/// What a class method is called on: the class, or a value of it.
EdgeCase of_class(const char* what, const std::string& call, const std::string& to,
                  const char* expected) {
    return {what,
            {{"a.swift", "class Till { func open(_ s: String) {} }\nclass Big: Till {\n"
                         "  class func open(_ n: Int) {}\n}\n"
                         "func run(b: Big) { " +
                             call + " }\n"}},
            "a.swift:run",
            "a.swift:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfTheClass, SwiftLabels,
    ::testing::Values(of_class("on the class", "Big.open(1)", "Big.open", "certain"),
                      of_class("no instance's", "Big.open(1)", "Till.open", "none"),
                      of_class("the method of a value", "Till.open(b)", "Till.open", "certain")));

/// `Till.open(s)`, whose `open` is `first` or, in an extension, `second`.
EdgeCase of_type(const char* what, const std::string& first, const std::string& second,
                 const std::string& to, const char* expected, const std::string& call = "open(s)") {
    return {what,
            {{"Package.swift", kManifest},
             {"Sources/Shop/a.swift",
              "class Till { " + first + " }\nfunc run(s: String, t: Till) { Till." + call + " }\n"},
             {"Sources/Shop/b.swift", "extension Till { " + second + " }\n"}},
            "Sources/Shop/a.swift:run",
            "Sources/Shop/" + to + ".swift:Till.open",
            expected};
}

// The method of a value, `Till.open(t)`, takes nothing yet: its labels are for the next call.
INSTANTIATE_TEST_SUITE_P(
    OfTheTypeWithAVariable, SwiftLabels,
    ::testing::Values(of_type("the one without a label", "static func open(_ path: String) {}",
                              "static func open(file: String) {}", "a", "certain"),
                      of_type("not the one with one", "static func open(_ path: String) {}",
                              "static func open(file: String) {}", "b", "none"),
                      of_type("wherever it stands", "static func open(file: String) {}",
                              "static func open(_ path: String) {}", "b", "certain"),
                      of_type("the method of a value", "func open(file: String) {}",
                              "static func open(url: String) {}", "a", "certain", "open(t)")));

/// `self.open(n)` of a list, in a type whose own `open` takes `own` and that has a protocol's too.
EdgeCase asked(const char* what, const std::string& own, const std::string& to,
               const char* expected) {
    return {what,
            {{"a.swift", "struct Item {}\ntypealias Items = [Item]\n"
                         "protocol Till { func open(_ x: [Item]) }\n"
                         "extension Till { func open(_ x: [Item]) {} }\nstruct Big: Till {\n"
                         "  func open(_ x: " +
                             own + ") {}\n  func run(n: Items) { self.open(n) }\n}\n"}},
            "a.swift:Big.run",
            "a.swift:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    WhatAProtocolAsksFor, SwiftLabels,
    ::testing::Values(asked("is not what takes one of them", "Item", "Big.open", "candidate"),
                      asked("may be meant beside it", "Item", "Till.open", "candidate"),
                      asked("nor what takes a number", "Int", "Big.open", "candidate"),
                      asked("is what takes the list", "[Item]", "Big.open", "certain"),
                      asked("may be, by another name", "Items", "Big.open", "certain")));

} // namespace
