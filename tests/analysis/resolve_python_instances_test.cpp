// What a Python value is an instance of, where another file has a part of the answer: the class
// that is called, a base of it, or the variable, the function and the attribute that hand the
// object on. `store = Store()` of one module with a `Store` of a second is a Store in a third.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonInstances : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonInstances, AreOfTheClassThatMadeThem) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kStores = "class Store:\n    def run(self):\n        return 1\n\n\n"
                            "class Other:\n    def run(self):\n        return 2\n\n\n"
                            "class Odd:\n    def __new__(cls) -> Other:\n        return Other()\n\n"
                            "    def run(self):\n        return 3\n\n\n"
                            "def build():\n    return Store()\n";
const std::string kImports = "from store import Odd, Other, Store, build\n\n\n";
const std::string kBox = kImports + "class Box:\n    spare = Store()\n\n"
                                    "    def __init__(self):\n        self.store = Store()\n";
const std::string kLow = kImports + "class Low(Store):\n    pass\n\n\n";

EdgeCase uses(const char* what, const std::string& db, const std::string& use,
              const std::string& expected = "certain", const std::string& from = "go",
              const std::string& to = "Store.run") {
    return {what,
            {{"store.py", kStores}, {"db.py", db}, {"use.py", use}},
            "use.py:" + from,
            "store.py:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    HandedOn, PythonInstances,
    ::testing::Values(
        uses("a module's variable", kImports + "store = Store()\n",
             "from db import store\n\n\ndef go():\n    store.run()\n"),
        uses("one that a function of a third file makes", kImports + "store = build()\n",
             "from db import store\n\n\ndef go():\n    store.run()\n"),
        uses("what a function gives", kImports + "def make():\n    return Store()\n",
             "from db import make\n\n\ndef go():\n    make().run()\n"),
        uses("and one that hands on another's", kImports + "def make():\n    return build()\n",
             "import db\n\n\ndef go():\n    store = db.make()\n    store.run()\n"),
        uses("an attribute", kBox,
             "from db import Box\n\n\ndef go(box: Box):\n    box.store.run()\n"),
        uses("an attribute of the class's body", kBox,
             "from db import Box\n\n\ndef go(box: Box):\n    box.spare.run()\n"),
        uses("an attribute of an attribute", kBox,
             "from db import Box\n\n\nclass Keep:\n    def __init__(self):\n"
             "        self.box = Box()\n\n    def go(self):\n        self.box.store.run()\n",
             "certain", "Keep.go"),
        uses("an attribute that a base in another file has", kBox,
             "from db import Box\n\n\nclass Tall(Box):\n    def go(self):\n"
             "        self.store.run()\n",
             "certain", "Tall.go"),
        uses("the class below has its own", kBox,
             "from db import Box\nfrom store import Other\n\n\nclass Tall(Box):\n"
             "    def go(self):\n        self.store.run()\n\n"
             "    def fill(self):\n        self.store = Other()\n",
             "candidate", "Tall.go", "Other.run"),
        uses("an attribute that a third file writes", kBox,
             "from db import Box\n\n\ndef go(box: Box):\n    box.store.run()\n\n\n"
             "def put(box, other):\n    box.store = other\n",
             "candidate"),
        uses("two of them", kImports + "store = Store()\nstore = Other()\n",
             "from db import store\n\n\ndef go():\n    store.run()\n", "candidate"),
        uses("a function that gives two",
             kImports + "def make(x):\n    if x:\n        return Store()\n    return Other()\n",
             "from db import make\n\n\ndef go():\n    make(1).run()\n", "candidate")));

/// A class that keeps a Store, and `method`, a use of it in there.
EdgeCase keeps(const char* what, const std::string& method, const std::string& expected = "certain",
               const std::string& to = "Store.run") {
    return uses(what, "",
                "import lib\n" + kImports +
                    "class Keep:\n    spare = Store()\n\n    def __init__(self):\n"
                    "        self.store = Store()\n\n" +
                    method,
                expected, "Keep.go", to);
}

// A decorator may make anything of a method, and in it `self` is still the object.
INSTANTIATE_TEST_SUITE_P(
    UnderADecorator, PythonInstances,
    ::testing::Values(
        keeps("a property", "    @property\n    def go(self):\n        self.store.run()\n"),
        keeps("its setter", "    @go.setter\n    def go(self, to):\n        self.store.run()\n"),
        keeps("a decorator of another file",
              "    @lib.skip('slow')\n    def go(self):\n        self.store.run()\n"),
        keeps("two of them", "    @lib.cached\n    @lib.skip('slow')\n    def go(self, x):\n"
                             "        self.store.run()\n"),
        keeps("what a property gives", "    @property\n    def held(self):\n"
                                       "        return self.store\n\n"
                                       "    def go(self):\n        self.held.run()\n"),
        keeps("what any other gives",
              "    @lib.cached\n    def held(self):\n"
              "        return self.store\n\n"
              "    def go(self):\n        self.held().run()\n",
              "candidate")));

// The class has what its body, or a class method, assigns: so has an instance of it.
INSTANTIATE_TEST_SUITE_P(
    OfTheClass, PythonInstances,
    ::testing::Values(
        keeps("set in a class method", "    @classmethod\n    def fill(cls):\n"
                                       "        cls.shared = Store()\n\n"
                                       "    def go(self):\n        self.shared.run()\n"),
        keeps("read in one", "    @classmethod\n    def go(cls):\n        cls.spare.run()\n"),
        keeps("by the name of the class", "    def go(self):\n        Keep.spare.run()\n"),
        keeps("two of them",
              "    @classmethod\n    def fill(cls):\n"
              "        cls.shared = Store()\n\n"
              "    def empty(self):\n        self.shared = Other()\n\n"
              "    def go(self):\n        self.shared.run()\n",
              "candidate", "Other.run"),
        // It may be a class below that is called.
        keeps("what the class makes",
              "    @classmethod\n    def go(cls):\n"
              "        made = cls()\n        made.run()\n",
              "candidate")));

INSTANTIATE_TEST_SUITE_P(
    BaseElsewhere, PythonInstances,
    ::testing::Values(
        uses("in a function", "", kLow + "def go():\n    low = Low()\n    low.run()\n"),
        uses("in a variable of the module", "",
             kLow + "low = Low()\n\n\ndef go():\n    low.run()\n"),
        uses("in a third file's", kLow + "low = Low()\n",
             "from db import low\n\n\ndef go():\n    low.run()\n"),
        uses("a class written in a function", "",
             kImports + "def go():\n    class Low(Store):\n        pass\n\n"
                        "    low = Low()\n    low.run()\n"),
        // What makes one is the base's `__new__`.
        uses("a base that makes another", "",
             kImports +
                 "class Low(Odd):\n    pass\n\n\ndef go():\n    low = Low()\n    low.run()\n",
             "certain", "go", "Other.run"),
        uses("and none of its own", "",
             kImports +
                 "class Low(Odd):\n    pass\n\n\ndef go():\n    low = Low()\n    low.run()\n",
             "none", "go", "Odd.run"),
        // `lib` is not here, and may say what `run` is.
        uses("behind one that is not here", "",
             "import lib\n" + kImports +
                 "class Low(lib.Base, Store):\n    pass\n\n\n"
                 "def go():\n    low = Low()\n    low.run()\n",
             "candidate"),
        uses("before one that is not here", "",
             "import lib\n" + kImports +
                 "class Low(Store, lib.Base):\n    pass\n\n\n"
                 "def go():\n    low = Low()\n    low.run()\n"),
        EdgeCase{"its own method, over one that is not here",
                 {{"out.py", "import lib\n\n\nclass Out(lib.Writer):\n    def start(self):\n"
                             "        return 1\n"},
                  {"use.py", "from out import Out\n\n\ndef go():\n    out = Out()\n"
                             "    out.start()\n"}},
                 "use.py:go",
                 "out.py:Out.start",
                 "certain"},
        EdgeCase{"the same in its own file",
                 {{"out.py", "import lib\n\n\nclass Out(lib.Writer):\n    def start(self):\n"
                             "        return 1\n\n\ndef go():\n    out = Out()\n"
                             "    out.start()\n"}},
                 "out.py:go",
                 "out.py:Out.start",
                 "certain"}));

} // namespace
