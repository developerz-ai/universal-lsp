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
                            "def build():\n    return Store()\n\n\n"
                            "def other():\n    return Other()\n";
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

/// `Low().up().run()`: `up`, of a base of Low, gives what `me` gives, which a third file has.
EdgeCase between(const char* what, const std::string& mid, const std::string& low) {
    const std::string above = "class Top:\n    def me(self):\n        return self\n\n"
                              "    def run(self):\n        return 1\n";
    std::map<std::string, std::string> files{{"top.py", above}};
    files[mid] += "from top import Top\n\n\nclass Mid(Top):\n    def up(self):\n"
                  "        return self.me()\n";
    files[low] += (mid == low ? "\n\n" : "from mid import Mid\n\n\n") +
                  std::string("class Low(Mid):\n    def run(self):\n        return 2\n\n\n"
                              "def go():\n    Low().up().run()\n");
    return {what, files, low + ":go", low + ":Low.run", "certain"};
}

INSTANTIATE_TEST_SUITE_P(OfAClassBelow, PythonInstances,
                         ::testing::Values(between("in one file with the one between", "low.py",
                                                   "low.py"),
                                           between("each in its own", "mid.py", "low.py")));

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
        uses("an attribute that a function made",
             kImports + "class Box:\n    def __init__(self):\n        self.store = build()\n",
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
             "def put(box: Box, other):\n    box.store = other\n",
             "candidate"),
        uses("two of them", kImports + "store = Store()\nstore = Other()\n",
             "from db import store\n\n\ndef go():\n    store.run()\n", "candidate"),
        uses("a function that gives two",
             kImports + "def make(x):\n    if x:\n        return Store()\n    return Other()\n",
             "from db import make\n\n\ndef go():\n    make(1).run()\n", "candidate")));

// What an import binds a name to is one of its values, where the same scope gives it another.
INSTANTIATE_TEST_SUITE_P(
    BesideAnImport, PythonInstances,
    ::testing::Values(
        uses("an import below another value", kImports + "store = Store()\n",
             kImports + "def go():\n    store = Other()\n    from db import store\n"
                        "    store.run()\n",
             "candidate"),
        uses("that other value", kImports + "store = Store()\n",
             kImports + "def go():\n    store = Other()\n    from db import store\n"
                        "    store.run()\n",
             "candidate", "go", "Other.run"),
        uses("an import, or else a call", kImports + "store = Store()\n",
             "from store import other\n\ntry:\n    from db import store\nexcept ImportError:\n"
             "    store = other()\n\n\ndef go():\n    store.run()\n",
             "candidate"),
        uses("that call", kImports + "store = Store()\n",
             "from store import other\n\ntry:\n    from db import store\nexcept ImportError:\n"
             "    store = other()\n\n\ndef go():\n    store.run()\n",
             "candidate", "go", "Other.run"),
        uses("an import, or else None", kImports + "store = Store()\n",
             "try:\n    from db import store\nexcept ImportError:\n    store = None\n\n\n"
             "def go():\n    store.run()\n"),
        uses("an import that hides the file's own", kImports + "store = Store()\n",
             kImports + "store = Other()\n\n\ndef go():\n    from db import store\n"
                        "    store.run()\n"),
        EdgeCase{"a module, or else an object",
                 {{"store.py", kStores},
                  {"db.py", "def run():\n    return 0\n"},
                  {"use.py", kImports + "try:\n    import db\nexcept ImportError:\n"
                                        "    db = Other()\n\n\ndef go():\n    db.run()\n"}},
                 "use.py:go",
                 "db.py:run",
                 "candidate"},
        EdgeCase{"a module, or else a stand-in without the function",
                 {{"far.py", "class Far:\n    def run(self):\n        return 0\n"},
                  {"db.py", "def run():\n    return 0\n"},
                  {"use.py", "try:\n    import db\nexcept ImportError:\n\n    class _Db:\n"
                             "        limit = 1\n\n    db = _Db()\n\n\ndef go():\n    db.run()\n"}},
                 "use.py:go",
                 "db.py:run",
                 "certain"},
        EdgeCase{"a stand-in that answers any name it lacks",
                 {{"far.py", "class Far:\n    def run(self):\n        return 0\n"},
                  {"db.py", "def run():\n    return 0\n"},
                  {"use.py", "try:\n    import db\nexcept ImportError:\n\n    class _Db:\n"
                             "        def __getattr__(self, name):\n            return print\n\n"
                             "    db = _Db()\n\n\ndef go():\n    db.run()\n"}},
                 "use.py:go",
                 "db.py:run",
                 "candidate"},
        EdgeCase{
            "a stand-in that answers any name",
            {{"far.py", "class Far:\n    def run(self):\n        return 0\n"},
             {"db.py", "def run():\n    return 0\n"},
             {"use.py", "try:\n    import db\nexcept ImportError:\n\n    class _Db:\n"
                        "        def __getattribute__(self, name):\n            return print\n\n"
                        "    db = _Db()\n\n\ndef go():\n    db.run()\n"}},
            "use.py:go",
            "db.py:run",
            "candidate"},
        EdgeCase{"a stand-in of a class that is not here",
                 {{"db.py", "def run():\n    return 0\n"},
                  {"use.py", "import lib\n\ntry:\n    import db\nexcept ImportError:\n\n"
                             "    class _Db(lib.Base):\n        limit = 1\n\n    db = _Db()\n\n\n"
                             "def go():\n    db.run()\n"}},
                 "use.py:go",
                 "db.py:run",
                 "candidate"}));

const std::string kChild = "class Child(Base):\n    def __init__(self):\n"
                           "        self.store = Other()\n";
const std::string kBase = "class Base:\n    store = Store()\n\n\n";
const std::string kOfClass = "\n\ndef go():\n    Child.store.run()\n";

// `Child.store` is no object's: the one that `__init__` gives to each is not found there.
INSTANTIATE_TEST_SUITE_P(
    OfTheClassItself, PythonInstances,
    ::testing::Values(uses("not what an object is given", "", kImports + kBase + kChild + kOfClass,
                           "candidate"),
                      uses("nor beside a base of another file", kImports + kBase,
                           kImports + "from db import Base\n\n\n" + kChild + kOfClass, "candidate"),
                      uses("nor by a class below", "",
                           kImports + kBase + kChild +
                               "\n\nclass Low(Child):\n    pass\n\n\n"
                               "def go():\n    Low.store.run()\n",
                           "candidate"),
                      uses("nor in a class method", "",
                           kImports + kBase + kChild +
                               "\n    @classmethod\n    def go(cls):\n"
                               "        cls.store.run()\n",
                           "candidate", "Child.go"),
                      uses("the object has it", "",
                           kImports + kBase + kChild + "\n\ndef go():\n    Child().store.run()\n",
                           "certain", "go", "Other.run"),
                      uses("where the body says it too, below", "",
                           kImports + kBase + kChild + "\n    store = Other()\n" + kOfClass,
                           "certain", "go", "Other.run"),
                      uses("where a class method gives it too", "",
                           kImports + kBase + kChild +
                               "\n    @classmethod\n    def fill(cls):\n"
                               "        cls.store = Other()\n" +
                               kOfClass,
                           "certain", "go", "Other.run")));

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

// None has no members: what is None at first, or is None again, is of the class that it is given.
INSTANTIATE_TEST_SUITE_P(
    BesideNone, PythonInstances,
    ::testing::Values(keeps("None first", "    def empty(self):\n        self.late = None\n\n"
                                          "    def fill(self):\n        self.late = Store()\n\n"
                                          "    def go(self):\n        self.late.run()\n"),
                      keeps("None last", "    def fill(self):\n        self.late = build()\n\n"
                                         "    def empty(self):\n        self.late = None\n\n"
                                         "    def go(self):\n        self.late.run()\n"),
                      keeps("None in the class",
                            "    late = None\n\n"
                            "    def fill(self):\n        self.late = Store()\n\n"
                            "    def go(self):\n        self.late.run()\n"),
                      keeps("a variable",
                            "    def go(self):\n        late = None\n        if self.spare:\n"
                            "            late = Store()\n        late.run()\n"),
                      keeps("None, and one of two",
                            "    def empty(self):\n        self.late = None\n\n"
                            "    def fill(self):\n        self.late = Store()\n\n"
                            "    def swap(self):\n        self.late = Other()\n\n"
                            "    def go(self):\n        self.late.run()\n",
                            "candidate"),
                      keeps("None and a number",
                            "    def empty(self):\n        self.late = None\n\n"
                            "    def fill(self):\n        self.late = Store()\n\n"
                            "    def swap(self):\n        self.late = 1\n\n"
                            "    def go(self):\n        self.late.run()\n",
                            "candidate")));

INSTANTIATE_TEST_SUITE_P(
    OneOfTwo, PythonInstances,
    ::testing::Values(
        keeps("one or None", "    def go(self):\n"
                             "        late = Store() if self.spare else None\n"
                             "        late.run()\n"),
        keeps("an attribute, one or None, and then one",
              "    def fill(self):\n        self.late = Store() if self.spare else None\n\n"
              "    def swap(self):\n        self.late = Store()\n\n"
              "    def go(self):\n        self.late.run()\n"),
        keeps("one or another",
              "    def go(self):\n"
              "        late = Store() if self.spare else Other()\n"
              "        late.run()\n",
              "candidate"),
        keeps("what is given, else one", "    def go(self, store: Store | None = None):\n"
                                         "        late = store or Store()\n"
                                         "        late.run()\n"),
        keeps("what an attribute is given, else one",
              "    def fill(self, store: Store | None = None):\n"
              "        self.late = store or Store()\n\n"
              "    def swap(self, store: Store):\n        self.late = store\n\n"
              "    def go(self):\n        self.late.run()\n"),
        // Whoever calls it may give an object of any class.
        keeps("one that no one says the class of",
              "    def go(self, store=None):\n"
              "        late = store or Store()\n"
              "        late.run()\n",
              "candidate"),
        keeps("and one that is filled",
              "    def go(self, store=None):\n"
              "        if store is None:\n            store = Store()\n"
              "        store.run()\n",
              "candidate")));

// What one place does with a value says nothing of what gave it, nor of who else has it.
INSTANTIATE_TEST_SUITE_P(
    HeldByAnother, PythonInstances,
    ::testing::Values(
        keeps("handed on, beside another",
              "    def take(self, x):\n        return x\n\n"
              "    def go(self):\n        late = Store()\n        self.take(late)\n"
              "        self.take(Other())\n        late.run()\n"),
        keeps("what a method gives, and one caller has another value too",
              "    def make(self):\n        return Store()\n\n"
              "    def mix(self):\n        late = self.make()\n        late = Other()\n"
              "        return late\n\n"
              "    def go(self):\n        self.make().run()\n"),
        keeps("nothing, and one caller has a Store too",
              "    def make(self):\n        raise NotImplementedError\n\n"
              "    def mix(self):\n        late = self.make()\n        late = Store()\n"
              "        return late\n\n"
              "    def go(self):\n        self.make().run()\n",
              "candidate"),
        keeps("nothing, awaited, and one caller has a Store too",
              "    async def make(self):\n        raise NotImplementedError\n\n"
              "    async def mix(self):\n        late = await self.make()\n"
              "        late = Store()\n        return late\n\n"
              "    async def go(self):\n        late = await self.make()\n        late.run()\n",
              "candidate")));

/// `method` of a class Row, and what `go` in there runs of it; `below`, what stands below the
/// class.
EdgeCase row(const char* what, const std::string& method, const std::string& expected = "certain",
             const std::string& from = "Row.go", const std::string& below = "") {
    return {what,
            {{"far.py", "class Far:\n    def run(self):\n        return 2\n"},
             {"row.py", "class Row:\n    def other(self) -> 'Row':\n        return Row()\n\n"
                        "    def run(self):\n        return 1\n\n" +
                            method + below}},
            "row.py:" + from,
            "row.py:Row.run",
            expected};
}

const std::string kEither = "    def either(self, n):\n        row = self\n        if n:\n"
                            "            row = self.other()\n        return row\n\n";

INSTANTIATE_TEST_SUITE_P(
    ItselfOrAnother, PythonInstances,
    ::testing::Values(
        row("itself, or what a method says is of its class",
            "    def go(self, n):\n        row = self\n        if n:\n"
            "            row = self.other()\n        row.run()\n"),
        row("the same in one expression",
            "    def go(self, n):\n        row = self.other() if n else self\n        row.run()\n"),
        row("that method, where another caller does so",
            kEither + "    def go(self):\n        self.other().run()\n"),
        row("another name of it, that has a second value",
            "    def go(self):\n        one = self\n        one = 3\n        two = self\n"
            "        two.run()\n        return one\n"),
        row("what gives either", kEither, "certain", "go",
            "\ndef go():\n    Row().either(1).run()\n"),
        row("asked of a class below", kEither, "candidate", "go",
            "\nclass Low(Row):\n    def run(self):\n        return 3\n\n\n"
            "def go():\n    Low().either(1).run()\n"),
        // The call stands above what it calls: the second `return` is read after it.
        EdgeCase{"itself, and further down another",
                 {{"row.py", "def go():\n    Row().either(1).run()\n\n\n"
                             "class Row:\n    def either(self, n):\n        if n:\n"
                             "            return self\n        return Far()\n\n"
                             "    def run(self):\n        return 1\n\n\n"
                             "class Far:\n    def run(self):\n        return 2\n"}},
                 "row.py:go",
                 "row.py:Row.run",
                 "candidate"}));

const std::string kNodes = "class Node:\n    def me(self):\n        return self\n\n"
                           "    def far(self):\n        return self.me()\n\n"
                           "    def into(self, box: 'Box'):\n        box.held = self\n\n"
                           "    def __enter__(self):\n        return self\n\n"
                           "    def __exit__(self, *why):\n        pass\n\n"
                           "    async def __aenter__(self):\n        return self\n\n"
                           "    async def __aexit__(self, *why):\n        pass\n\n"
                           "    def run(self):\n        return 1\n\n\n"
                           "class Leaf(Node):\n    def run(self):\n        return 2\n\n\n"
                           "class Box:\n    def get(self):\n        return self.held\n\n"
                           "    def run(self):\n        return 3\n\n\n";

/// `use`, a function `go` beside kNodes or in a file of its own.
EdgeCase itself(const char* what, const std::string& use, const std::string& to,
                const std::string& expected = "certain") {
    return {what,
            {{"node.py", kNodes}, {"use.py", "from node import Box, Leaf, Node\n\n\n" + use}},
            "use.py:go",
            "node.py:" + to,
            expected};
}

class PythonItself : public PythonInstances {};

// What gives `self` gives the object it is called on, whichever class wrote it.
TEST_P(PythonItself, IsTheObjectItIsCalledOn) {
    auto here = GetParam();
    const auto& use = here.files.at("use.py");
    here.files = {{"node.py", kNodes + use.substr(use.find("\n\n\n") + 3)}};
    here.from = "node.py:go";
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
    EXPECT_EQ(test::edge(here), here.expected) << here.what << ", in one file";
}

INSTANTIATE_TEST_SUITE_P(
    Itself, PythonItself,
    ::testing::Values(
        itself("the class below", "def go():\n    Leaf().me().run()\n", "Leaf.run"),
        itself("not the one above", "def go():\n    Leaf().me().run()\n", "Node.run", "none"),
        itself("the class", "def go():\n    Node().me().run()\n", "Node.run"),
        itself("by a variable",
               "def go():\n    leaf = Leaf()\n    same = leaf.me()\n    same.run()\n", "Leaf.run"),
        itself("what hands it on", "def go():\n    Leaf().far().run()\n", "Leaf.run"),
        itself("what another object keeps", "def go():\n    Box().get().run()\n", "Box.run",
               "none"),
        itself("a context", "def go():\n    with Leaf() as leaf:\n        leaf.run()\n",
               "Leaf.run"),
        itself("the second of two",
               "def go():\n    with Node() as node, Leaf() as leaf:\n        leaf.run()\n",
               "Leaf.run"),
        itself("a context that has none", "def go():\n    with Box() as box:\n        box.run()\n",
               "Box.run", "candidate")));

INSTANTIATE_TEST_SUITE_P(Awaited, PythonInstances,
                         ::testing::Values(EdgeCase{
                             "an asynchronous context",
                             {{"node.py", kNodes +
                                              "async def go():\n    async with Leaf() as leaf:\n"
                                              "        leaf.run()\n"}},
                             "node.py:go",
                             "node.py:Leaf.run",
                             "certain"}));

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
