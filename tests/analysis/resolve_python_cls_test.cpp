// `cls` is the class that a method is called on where it is the first parameter, as `self` is the
// object: `cls.side` is the nearest class's `side`, and `cls.side = 1` declares it
// (extract/called_on.hpp, extract/collector_attributes.cpp). Any other `cls` is any class.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonCls : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonCls, IsTheClassItIsCalledOn) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kBox = "class Box:\n    high = 1\n\n    @classmethod\n    def set(cls):\n"
                         "        cls.side = 1\n        cls.low, cls.deep = 2, 3\n\n"
                         "    @classmethod\n    def make(cls):\n"
                         "        return cls.side, cls.high, cls.set()\n\n"
                         "    def area(self):\n        return self.side * self.low\n\n\n"
                         "class Other:\n    high = 2\n    side = 2\n    low = 2\n\n"
                         "    def set(self):\n        pass\n";

EdgeCase box(const char* what, const std::string& from, const std::string& to,
             const std::string& expected) {
    return {what, {{"box.py", kBox}}, "box.py:" + from, "box.py:" + to, expected};
}

INSTANTIATE_TEST_SUITE_P(
    InItsClass, PythonCls,
    ::testing::Values(box("what the body has", "Box.make", "Box.high", "certain"),
                      box("and not another class's", "Box.make", "Other.high", "none"),
                      box("a method", "Box.make", "Box.set", "certain"),
                      box("nor another's", "Box.make", "Other.set", "none"),
                      box("what a class method assigns", "Box.make", "Box.side", "certain"),
                      box("read of an object", "Box.area", "Box.side", "certain"),
                      box("and not another's", "Box.area", "Other.side", "none"),
                      box("one of two", "Box.area", "Box.low", "certain"),
                      box("where it is written", "Box.set", "Box.side", "certain")));

/// `text` is what stands in a class Tall whose base is the Box of box.py.
EdgeCase tall(const char* what, const std::string& text, const std::string& to,
              const std::string& expected = "certain", const std::string& from = "use.py:Tall.go") {
    return {what,
            {{"box.py", kBox}, {"use.py", "from box import Box\n\n\nclass Tall(Box):\n" + text}},
            from,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    BelowABase, PythonCls,
    ::testing::Values(
        tall("read of an object", "    def go(self):\n        return self.side\n",
             "box.py:Box.side"),
        tall("read of the class", "    @classmethod\n    def go(cls):\n        return cls.side\n",
             "box.py:Box.side"),
        tall("a method", "    @classmethod\n    def go(cls):\n        cls.set()\n",
             "box.py:Box.set"),
        tall("in a function of the method",
             "    @classmethod\n    def go(cls):\n        return lambda: cls.high\n",
             "box.py:Box.high"),
        tall("the body of the base declares it",
             "    @classmethod\n    def go(cls):\n        cls.high = 3\n", "box.py:Box.high"),
        tall("a class that somebody hands on", "    def go(self, cls):\n        return cls.side\n",
             "box.py:Box.side", "candidate"),
        tall("the first of a static method",
             "    @staticmethod\n    def go(cls):\n        return cls.side\n", "box.py:Box.side",
             "candidate"),
        // Python calls these on the class though no `@classmethod` says so, and some write it.
        tall("a class that is made here", "    def __new__(cls):\n        return cls.high\n",
             "box.py:Box.high", "certain", "use.py:Tall.__new__"),
        tall("one whose __new__ says what it is",
             "    @staticmethod\n    def __new__(cls):\n        return cls.high\n",
             "box.py:Box.high", "certain", "use.py:Tall.__new__"),
        tall("a class below", "    def __init_subclass__(cls):\n        cls.set()\n",
             "box.py:Box.set", "certain", "use.py:Tall.__init_subclass__"),
        tall("what another decorator makes of it",
             "    @validator(\"high\")\n    def go(cls, given):\n        return cls.high\n",
             "box.py:Box.high"),
        // An object has what its class has, whatever its method calls it.
        tall("an object", "    def go(cls):\n        return cls.high\n", "box.py:Box.high"),
        tall("a function's own",
             "    @classmethod\n    def go(cls):\n        def tell(cls):\n"
             "            return cls.side\n\n        return tell\n",
             "box.py:Box.side", "none")));

/// `body` is that of a class method `go(cls, all)`.
EdgeCase given(const char* what, const std::string& body,
               const std::string& parameters = "cls, all") {
    return tall(what, "    @classmethod\n    def go(" + parameters + "):\n" + body,
                "box.py:Box.set", "candidate");
}

INSTANTIATE_TEST_SUITE_P(
    GivenToSomethingElse, PythonCls,
    ::testing::Values(given("another class", "        cls = all\n        cls.set()\n"),
                      given("each of several", "        for cls in all:\n            cls.set()\n"),
                      given("one of a pair", "        cls, first = all\n        cls.set()\n"),
                      given("a list of them", "        return [cls.set() for cls in all]\n"),
                      given("what a lambda takes",
                            "        return map(lambda cls: cls.set(), all)\n"),
                      given("all that it is given", "        return cls.set()\n", "*cls")));

/// Whether a class Desk that has no `side` has one by `cls.side = 1` in its method `go`, which is
/// `head`, down to its body, and `body` before that.
EdgeCase declares(const char* what, const std::string& head, const std::string& body,
                  const std::string& expected, const std::string& before = "",
                  const std::string& behind = "") {
    return {
        what,
        {{"desk.py", before + "class Desk:\n" + head + body + "        cls.side = 1\n" + behind}},
        "desk.py:Desk.go",
        "desk.py:Desk.side",
        expected};
}

INSTANTIATE_TEST_SUITE_P(
    IsDeclaredByIt, PythonCls,
    ::testing::Values(
        declares("on the class", "    @classmethod\n    def go(cls):\n", "", "certain"),
        declares("on an object that is called so", "    def go(cls):\n", "", "certain"),
        declares("behind a comment", "    @classmethod\n    def go(  # noqa\n        cls):\n", "",
                 "certain"),
        declares("on another class", "    @classmethod\n    def go(cls, other):\n",
                 "        cls = other\n", "none"),
        declares("on each of several", "    @classmethod\n    def go(cls, all):\n",
                 "        for cls in all:\n            pass\n", "none"),
        declares("on what a static method is given",
                 "    @staticmethod  # a hook\n    def go(cls):\n", "", "none"),
        declares("or an abstract one", "    @abc.abstractstaticmethod\n    def go(cls):\n", "",
                 "none"),
        declares("by another name for it", "    @static\n    def go(cls):\n", "", "none",
                 "from builtins import staticmethod as static\n"),
        declares("on a line of several", "    @static\n    def go(cls):\n", "", "none",
                 "from builtins import (object as root,\n    staticmethod as static)\n"),
        declares("or that is given to it", "    @static\n    def go(cls):\n", "", "none",
                 "static = staticmethod\n"),
        declares("or made one below", "    def go(cls):\n", "", "none", "",
                 "\n    go = staticmethod(go)\n"),
        declares("by a name that another has", "    @static\n    def go(cls):\n", "", "certain",
                 "from builtins import staticmethod as plain, classmethod as static\n"),
        declares("by a decorator whose name only ends so",
                 "    @not_staticmethod\n    def go(cls):\n", "", "certain")));

/// The same where a function in `go` assigns it, whose body is `body`, and an object is asked.
EdgeCase assigned(const char* what, const std::string& body, const std::string& expected) {
    return {what,
            {{"desk.py", "class Desk:\n    @classmethod\n    def go(cls, other):\n"
                         "        def tell():\n" +
                             body +
                             "            cls.side = 1\n\n        return tell\n\n"
                             "    def area(self):\n        return self.side\n"}},
            "desk.py:Desk.area",
            "desk.py:Desk.side",
            expected};
}

INSTANTIATE_TEST_SUITE_P(InAFunctionInIt, PythonCls,
                         ::testing::Values(assigned("on the class", "", "certain"),
                                           assigned("on what that calls so itself",
                                                    "            cls = other\n", "none")));

const std::string kStores = "class Store:\n    def open(self):\n        return 1\n\n\n"
                            "class Fake:\n    def open(self):\n        return 2\n";

/// What `Keep` of keep.py keeps, and `more`, a class in another file that has a say in it.
EdgeCase keeps(const char* what, const std::string& body, const std::string& more,
               const std::string& expected, const std::string& from = "keep.py:Keep.go") {
    return {what,
            {{"store.py", kStores},
             {"keep.py", "from store import Store\n\n\nclass Keep:\n" + body +
                             "\n    def go(self):\n        self.till.open()\n"},
             {"more.py", "from keep import Keep\nfrom store import Fake\n\n\n" + more}},
            from,
            "store.py:Store.open",
            expected};
}

const std::string kFill = "    @classmethod\n    def fill(cls):\n        cls.till = Store()\n";
const std::string kSpare = "    till = Store()\n";

INSTANTIATE_TEST_SUITE_P(
    WhatItKeeps, PythonCls,
    ::testing::Values(
        keeps("of the class that made it", kFill, "", "certain"),
        keeps("in a class below", kFill,
              "class Low(Keep):\n    def went(self):\n        self.till.open()\n", "certain",
              "more.py:Low.went"),
        keeps("another class has one of its own", kSpare,
              "class Box:\n    @classmethod\n    def fill(cls):\n        cls.till = Fake()\n",
              "certain"),
        keeps("whoever hands on a class may mean this one", kSpare,
              "class Field:\n    def contribute(self, cls):\n        cls.till = Fake()\n",
              "candidate")));

} // namespace
