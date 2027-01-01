// The names that a class's body binds are seen by its own statements, from where each is bound, and
// by nothing that is a function in it: no method, no `lambda` and no comprehension
// (extract/past_class.hpp, resolve/python_scopes.hpp). What is read before one of those is entered
// is read in the body: a default, a decorator, an annotation, the first iterable.
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonClassScopes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonClassScopes, AreSeenFromTheStatementsOfTheBody) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

struct Read {
    const char* what;
    /// Of a class Box that binds `size = 2`, below a `size = 1` of the module.
    std::string text;
    std::string from;
};

/// Each of `reads` means the `size` of `to`, and not that of `other`.
std::vector<EdgeCase> mean(const std::vector<Read>& reads, const std::string& to,
                           const std::string& other) {
    std::vector<EdgeCase> out;
    for (const auto& [what, text, from] : reads) {
        const std::map<std::string, std::string> files{
            {"a.py", "size = 1\n\n\ndef deco(x):\n    return lambda f: f\n\n\nclass Box:\n"
                     "    size = 2\n" +
                         text}};
        out.push_back({what, files, "a.py:" + from, "a.py:" + to, "certain"});
        out.push_back({what, files, "a.py:" + from, "a.py:" + other, "none"});
    }
    return out;
}

INSTANTIATE_TEST_SUITE_P(
    TheBody, PythonClassScopes,
    ::testing::ValuesIn(mean(
        {
            {"a statement", "    area = size * 2\n", "Box.area"},
            {"a default", "    def go(self, n=size):\n        return n\n", "Box.go"},
            {"a default with a type", "    def go(self, n: int = size):\n        return n\n",
             "Box.go"},
            {"a default of an async one", "    async def go(self, *, n=size):\n        return n\n",
             "Box.go"},
            {"a default that has the name", "    def go(self, size=size):\n        return size\n",
             "Box.go"},
            {"an annotation", "    def go(self, n: size):\n        return n\n", "Box.go"},
            {"one in quotes", "    def go(self, n: \"size\"):\n        return n\n", "Box.go"},
            {"what it gives", "    def go(self) -> size:\n        return 1\n", "Box.go"},
            {"a decorator", "    @deco(size)\n    def go(self):\n        return 1\n", "Box"},
            {"the default of a lambda", "    go = lambda self, n=size: n\n", "Box.go"},
            {"the first iterable", "    all = [k for k in range(size)]\n", "Box.all"},
            {"the first iterable of a default",
             "    def go(self, n=[k for k in range(size)]):\n        return n\n", "Box.go"},
            {"the head of a class", "    class Lid(deco(size)):\n        pass\n", "Box.Lid"},
            {"a default under a condition",
             "    if size:\n        def go(self, n=size):\n            return n\n", "Box.go"},
        },
        "Box.size", "size")));

INSTANTIATE_TEST_SUITE_P(
    NoFunctionInIt, PythonClassScopes,
    ::testing::ValuesIn(mean(
        {
            {"a method", "    def go(self):\n        return size\n", "Box.go"},
            {"a lambda", "    go = lambda self: size\n", "Box.go"},
            {"a lambda that is handed on", "    go = property(lambda self: size)\n", "Box.go"},
            {"a lambda in a default", "    def go(self, n=lambda: size):\n        return n\n",
             "Box.go"},
            {"a lambda in a decorator",
             "    @deco(lambda: size)\n    def go(self):\n        return 1\n", "Box"},
            {"a list", "    all = [size for _ in \"ab\"]\n", "Box.all"},
            {"a set", "    all = {size for _ in \"ab\"}\n", "Box.all"},
            {"a dictionary", "    all = {size: k for k in \"ab\"}\n", "Box.all"},
            {"a generator", "    all = tuple(size for _ in \"ab\")\n", "Box.all"},
            {"a condition", "    all = [k for k in \"ab\" if size]\n", "Box.all"},
            {"the second iterable", "    all = [k for _ in \"a\" for k in range(size)]\n",
             "Box.all"},
            {"what the first `for` gives a value", "    all = [k for size.side in \"ab\"]\n",
             "Box.all"},
            {"one of several that it does", "    all = [k for size.side, n in pairs]\n", "Box.all"},
            {"one in brackets", "    all = [k for k, (n, *size[0]) in pairs]\n", "Box.all"},
            {"one in the first iterable", "    all = [k for k in [size for _ in \"a\"]]\n",
             "Box.all"},
            {"a class in it", "    class Lid:\n        high = size\n", "Box.Lid.high"},
            {"a lambda in that",
             "    class Lid:\n        size = 3\n        go = lambda self: size\n", "Box.Lid.go"},
            {"a default in that",
             "    class Lid:\n        def go(self, n=size):\n"
             "            return n\n",
             "Box.Lid.go"},
        },
        "size", "Box.size")));

const std::string kLib = "DOMAIN = 1\n\n\ndef make():\n    return 1\n\n\nclass Row:\n    pass\n";

EdgeCase box(const char* what, const std::string& body, const std::string& from,
             const std::string& to, const std::string& expected) {
    return {
        what,
        {{"lib.py", kLib}, {"a.py", "from lib import DOMAIN, Row, make\n\n\nclass Box:\n" + body}},
        "a.py:" + from,
        to,
        expected};
}

// A statement reads what stands above it, and what the module has as long as nothing does.
INSTANTIATE_TEST_SUITE_P(
    AboveAndBelow, PythonClassScopes,
    ::testing::Values(
        box("its own value", "    DOMAIN = DOMAIN\n", "Box.DOMAIN", "lib.py:DOMAIN", "certain"),
        box("is not itself", "    DOMAIN = DOMAIN\n", "Box.DOMAIN", "a.py:Box.DOMAIN", "none"),
        box("a method further down",
            "    first = make()\n\n    def make(self):\n        return 2\n", "Box.first",
            "lib.py:make", "certain"),
        box("which it is not", "    first = make()\n\n    def make(self):\n        return 2\n",
            "Box.first", "a.py:Box.make", "none"),
        box("a class called as its base", "    class Row(Row):\n        pass\n", "Box.Row",
            "lib.py:Row", "certain"),
        box("the type of a method that has its name",
            "    @property\n    def Row(self) -> Row:\n        return 1\n", "Box.Row", "lib.py:Row",
            "certain"),
        // What a condition gives the class has no row, so neither it nor the module's is meant for
        // certain.
        box("a value under a condition",
            "    if make():\n        Row = int\n\n    def go(self) -> Row:\n        return 1\n",
            "Box.go", "a.py:Box.Row", "none"),
        box("nor the module's then",
            "    if make():\n        Row = int\n\n    def go(self) -> Row:\n        return 1\n",
            "Box.go", "lib.py:Row", "none"),
        box("a class under a condition",
            "    if make():\n        class Row:\n            pass\n\n"
            "    def go(self) -> Row:\n        return 1\n",
            "Box.go", "a.py:Box.Row", "candidate"),
        box("or the module's, where it does not hold",
            "    if make():\n        class Row:\n            pass\n\n"
            "    def go(self) -> Row:\n        return 1\n",
            "Box.go", "lib.py:Row", "candidate"),
        box("one that nothing else is called like",
            "    if make():\n        class Lid:\n            pass\n\n"
            "    def go(self) -> Lid:\n        return 1\n",
            "Box.go", "a.py:Box.Lid", "certain"),
        box("nor is a method there the only one",
            "    if DOMAIN:\n        def make(n=1):\n            return n\n\n    first = make()\n",
            "Box.first", "lib.py:make", "candidate"),
        // The first `def wide` and the one of the setter are one property.
        box("a property that is told more",
            "    @property\n    def wide(self):\n        return 1\n\n    @wide.setter\n"
            "    def wide(self, v):\n        pass\n\n    both = wide\n",
            "Box.both", "a.py:Box.wide", "candidate")));

EdgeCase import(const char* what, const std::string& text, const std::string& from,
                const std::string& expected) {
    return {what,
            {{"lib.py", kLib}, {"a.py", "class Box:\n    from lib import make\n\n" + text}},
            "a.py:" + from,
            "lib.py:make",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnImportInIt, PythonClassScopes,
    ::testing::Values(
        import("a statement", "    all = make()\n", "Box.all", "certain"),
        import("a default", "    def go(self, n=make()):\n        return n\n", "Box.go", "certain"),
        import("a lambda", "    go = lambda self: make()\n", "Box.go", "none"),
        import("a comprehension", "    all = [make() for _ in \"ab\"]\n", "Box.all", "none"),
        import("a method", "    def go(self):\n        return make()\n", "Box.go", "none")));

/// `side` is a Till in Box, and a Desk in the module: which `open` is called there?
std::vector<EdgeCase> opens(const std::vector<Read>& reads, const std::string& to,
                            const std::string& other) {
    const std::string stores = "class Till:\n    def open(self):\n        return 1\n\n\n"
                               "class Desk:\n    def open(self):\n        return 2\n";
    std::vector<EdgeCase> out;
    for (const auto& [what, text, from] : reads) {
        const auto body = "\n\nside = Desk()\n\n\nclass Box:\n    side = Till()\n" + text;
        const std::map<std::string, std::string> here{{"a.py", stores + body}};
        const std::map<std::string, std::string> there{
            {"lib.py", stores}, {"a.py", "from lib import Desk, Till\n" + body}};
        out.push_back({what, here, "a.py:" + from, "a.py:" + to + ".open", "certain"});
        out.push_back({what, here, "a.py:" + from, "a.py:" + other + ".open", "none"});
        out.push_back({what, there, "a.py:" + from, "lib.py:" + to + ".open", "certain"});
        out.push_back({what, there, "a.py:" + from, "lib.py:" + other + ".open", "none"});
    }
    return out;
}

INSTANTIATE_TEST_SUITE_P(
    WhatAValueHas, PythonClassScopes,
    ::testing::ValuesIn(opens({{"of the body", "    first = side.open()\n", "Box.first"},
                               {"of a default",
                                "    def go(self, n=side.open()):\n"
                                "        return n\n",
                                "Box.go"},
                               {"of the first iterable", "    all = [k for k in side.open()]\n",
                                "Box.all"}},
                              "Till", "Desk")));

INSTANTIATE_TEST_SUITE_P(
    WhatAValueOfTheModuleHas, PythonClassScopes,
    ::testing::ValuesIn(
        opens({{"of a lambda", "    go = lambda self: side.open()\n", "Box.go"},
               {"of a comprehension", "    all = [side.open() for _ in \"ab\"]\n", "Box.all"},
               {"of a method", "    def go(self):\n        return side.open()\n", "Box.go"}},
              "Desk", "Till")));

/// `Lid` is a class of Box, with an `open` of its own, and one of the module.
EdgeCase lid(const char* what, const std::string& text, const std::string& from,
             const std::string& to, const std::string& expected) {
    const std::string kLid = "class Lid:\n    def open(self):\n        return 1\n";
    return {what,
            {{"a.py", kLid +
                          "\n\nclass Box:\n    class Lid:\n        def open(self):\n"
                          "            return 2\n\n" +
                          text}},
            "a.py:" + from,
            "a.py:" + to,
            expected};
}

const std::string kBelow = "    class Low(Lid):\n        def go(self):\n"
                           "            return self.open()\n";
const std::string kHere = "    def go(self, n: Lid):\n        return n.open()\n";
const std::string kInside = "    def go(self):\n        return Lid().open()\n";

INSTANTIATE_TEST_SUITE_P(
    AClassInIt, PythonClassScopes,
    ::testing::Values(lid("is a base there", kBelow, "Box.Low", "Box.Lid", "certain"),
                      lid("and no other is", kBelow, "Box.Low", "Lid", "none"),
                      lid("hands on what it has", kBelow, "Box.Low.go", "Box.Lid.open", "certain"),
                      lid("and none of the other's", kBelow, "Box.Low.go", "Lid.open", "none"),
                      lid("is the type of a parameter", kHere, "Box.go", "Box.Lid", "certain"),
                      lid("with what that has", kHere, "Box.go", "Box.Lid.open", "certain"),
                      lid("is not seen by a method", kInside, "Box.go", "Lid", "certain"),
                      lid("nor is what it has", kInside, "Box.go", "Box.Lid.open", "none")));

class PythonClassSave : public testing::TestWithParam<test::Save> {};

TEST_P(PythonClassSave, LeavesWhatAFreshGraphSays) {
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::leaves_what_a_fresh_graph_says(GetParam(), start);
    }
}

const std::string kSizes = "size = 1\n\n\nclass Box:\n    size = 2\n";

INSTANTIATE_TEST_SUITE_P(
    OfOneFile, PythonClassSave,
    testing::Values(
        test::Save{"the text moves",
                   {{"a.py", kSizes + "    go = lambda self: size\n"}},
                   {{"a.py", "# one\n# more\n" + kSizes + "    go = lambda self: size\n"}},
                   test::Save::Changes::nothing},
        test::Save{"a value turns into a function",
                   {{"a.py", kSizes + "    go = 1000 * 10 + size\n"}},
                   {{"a.py", kSizes + "    go = lambda s=1: size\n"}},
                   test::Save::Changes::nothing},
        test::Save{"what the class has comes to stand below",
                   {{"a.py", kSizes + "    go = size\n"}},
                   {{"a.py", "size = 1\n\n\nclass Box:\n    go = size\n    size = 2\n"}},
                   test::Save::Changes::nothing}));

} // namespace
