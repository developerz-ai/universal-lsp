// A class that a Python name holds (`client_class = Client`), what a call of it makes, and what
// files write on an object: `client.force_login()` of Django's tests is a Client's by all three.
// What a method gives its object is what the object has, unless code that says of what class its
// own object is gives it something else (resolve/member_writes.hpp).
#include "edge_cases.hpp"

#include <map>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using Files = std::map<std::string, std::string>;

const std::string kStores = "class Store:\n    def open(self):\n        return 1\n\n"
                            "    @staticmethod\n    def make():\n        return 2\n\n\n"
                            "class Other:\n    def open(self):\n        return 3\n\n"
                            "    @staticmethod\n    def make():\n        return 4\n\n\n"
                            "class Till:\n    def __call__(self):\n        return Other()\n\n"
                            "    def open(self):\n        return 5\n\n\n"
                            "def build():\n    return Other()\n";
const std::string kImports = "from store import Other, Store, Till, build\n\n\n";

class PythonHeldClass : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonHeldClass, MakesItsOwn) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `box`, the text of box.py behind its imports, and `more` of more.py, which has those of box.py.
EdgeCase holds(const char* what, const std::string& box, const std::string& more,
               const std::string& from, const std::string& expected = "certain",
               const std::string& to = "Store.open") {
    return {
        what,
        {{"store.py", kStores},
         {"box.py", kImports + box},
         {"more.py", "import box\nfrom box import *\nfrom store import Other, Store\n\n\n" + more}},
        from,
        "store.py:" + to,
        expected};
}

const std::string kKind = "class Box:\n    kind = Store\n\n"
                          "    def __init__(self):\n        self.store = self.kind()\n\n"
                          "    def go(self):\n        self.kind().open()\n\n"
                          "    def went(self):\n        self.store.open()\n\n"
                          "    def make(self):\n        self.kind.make()\n";

INSTANTIATE_TEST_SUITE_P(
    InItsFile, PythonHeldClass,
    ::testing::Values(holds("an attribute of the class is called", kKind, "", "box.py:Box.go"),
                      holds("another attribute has what that gave", kKind, "", "box.py:Box.went"),
                      holds("a method of the class itself", kKind, "", "box.py:Box.make", "certain",
                            "Store.make"),
                      holds("and of no other class", kKind, "", "box.py:Box.make", "none",
                            "Other.make"),
                      holds("a variable of the module",
                            "kind = Store\n\n\ndef go():\n    kind().open()\n", "", "box.py:go"),
                      holds("a variable of a function",
                            "def go():\n    kind = Store\n    kind().open()\n", "", "box.py:go"),
                      holds("one of two classes",
                            "def go(far):\n    kind = Store\n    if far:\n        kind = Other\n"
                            "    kind().open()\n",
                            "", "box.py:go", "candidate"),
                      holds("a function", "def go():\n    kind = build\n    kind().open()\n", "",
                            "box.py:go", "candidate"),
                      holds("a parameter that is called like a class",
                            "def go(Store):\n    kind = Store\n    kind().open()\n", "",
                            "box.py:go", "candidate"),
                      holds("a loop's variable that is called so",
                            "def go(kinds):\n    for Store in kinds:\n        kind = Store\n"
                            "        kind().open()\n",
                            "", "box.py:go", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    InAnotherFile, PythonHeldClass,
    ::testing::Values(holds("called on an object", kKind,
                            "def go(it: Box):\n    it.kind().open()\n", "more.py:go"),
                      holds("called in a class below", kKind,
                            "class Low(Box):\n    def low(self):\n        self.kind().open()\n",
                            "more.py:Low.low"),
                      holds("what it made", kKind,
                            "class Low(Box):\n    def low(self):\n        self.store.open()\n",
                            "more.py:Low.low"),
                      holds("a variable of the module", "kind = Store\n",
                            "from box import kind\n\n\ndef go():\n    kind().open()\n",
                            "more.py:go"),
                      holds("a variable of the module by its path", "kind = Store\n",
                            "def go():\n    box.kind().open()\n", "more.py:go"),
                      // `Till.__call__` gives an Other.
                      holds("an object that is called", "till = Till()\n",
                            "from box import till\n\n\ndef go():\n    till().open()\n",
                            "more.py:go", "candidate", "Till.open"),
                      holds("an attribute that is an object and called",
                            "class Box:\n    def __init__(self):\n        self.till = Till()\n",
                            "def go(it: Box):\n    it.till().open()\n", "more.py:go", "candidate",
                            "Till.open"),
                      holds("a class below holds another", kKind,
                            "class Low(Box):\n    kind = Other\n", "box.py:Box.go", "candidate"),
                      holds("which says nothing of a third", kKind,
                            "class Low(Box):\n    kind = Other\n\n\n"
                            "class Tall(Box):\n    def go(self):\n        self.kind().open()\n",
                            "more.py:Tall.go"),
                      holds("and nothing of what the third keeps", kKind,
                            "class Low(Box):\n    kind = Other\n\n\n"
                            "class Tall(Box):\n    def go(self):\n        self.store.open()\n",
                            "more.py:Tall.go")));

class PythonGiven : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonGiven, IsWhatAnObjectHas) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kBox = "class Box:\n    def __init__(self):\n        self.store = Store()\n\n"
                         "    def go(self):\n        self.store.open()\n";
const std::string kIssue = "\n\nclass Issue:\n    pass\n\n\ndef make_box():\n    return Box()\n"
                           "\n\ndef make_issue():\n    return Issue()\n\n\nit = Box()\n";

/// `text` of more.py writes `store` on something, and `Box.go` reads that of a Box.
EdgeCase writes(const char* what, const std::string& text, const std::string& expected) {
    return holds(what, kBox + kIssue, "from box import it\n\n\n" + text, "box.py:Box.go", expected);
}

INSTANTIATE_TEST_SUITE_P(
    ByAnotherFile, PythonGiven,
    ::testing::Values(
        writes("a parameter that nothing types", "def put(far, x):\n    far.store = x\n",
               "certain"),
        writes("an element of it",
               "def put(all, x):\n    for each in all:\n"
               "        each.store = x\n        all[0].store = x\n",
               "certain"),
        writes("an object of an imported class that is no Box",
               "def put(x):\n    issue = Issue()\n    issue.store = x\n", "certain"),
        writes("what an imported function gives, no Box",
               "def put(x):\n    issue = make_issue()\n    issue.store = x\n", "certain"),
        writes("a Box", "def put(x):\n    far = Box()\n    far.store = x\n", "candidate"),
        writes("a Box by the module", "def put(x):\n    far = box.Box()\n    far.store = x\n",
               "candidate"),
        writes("a parameter that is a Box", "def put(far: Box, x):\n    far.store = x\n",
               "candidate"),
        writes("a Box that an imported function gives",
               "def put(x):\n    far = make_box()\n    far.store = x\n", "candidate"),
        writes("an imported object", "def put(x):\n    it.store = x\n", "candidate"),
        writes("an imported object by its module", "def put(x):\n    box.it.store = x\n",
               "candidate"),
        writes("the class", "def put(x):\n    Box.store = x\n", "candidate"),
        writes("a class that somebody hands on",
               "class Field:\n    def __set_name__(self, cls, name):\n        cls.store = name\n",
               "candidate"),
        writes("the class of whatever it is, in a variable",
               "def put(far, x):\n    kind = type(far)\n    kind.store = x\n", "candidate"),
        writes("the class of whatever it is", "def put(far, x):\n    type(far).store = x\n",
               "candidate"),
        writes("the class of an object of another",
               "class Issues:\n    def put(self, x):\n        self.__class__.store = x\n",
               "certain"),
        writes("the class of an object below",
               "class Low(Box):\n    def put(self, x):\n        self.__class__.store = x\n",
               "candidate"),
        writes("a class below", "class Low(Box):\n    def put(self, x):\n        self.store = x\n",
               "candidate")));

/// `put` of more.py writes the `store` that the body of Box gives, on its `far`.
EdgeCase given_in_the_body(const char* what, const std::string& put,
                           const std::string& expected = "candidate") {
    return holds(
        what, "class Box:\n    store = Store()\n\n    def go(self):\n        self.store.open()\n",
        "import typing\nfrom typing import Any as Dynamic, TypeVar\n\nT = TypeVar(\"T\")\n"
        "type Some = Other | box.Box\n\n\n"
        "class Has(typing.Protocol):\n    store: object\n\n\n" +
            put + "\n    far.store = x\n",
        "box.py:Box.go", expected);
}

INSTANTIATE_TEST_SUITE_P(
    WhereItIsRead, PythonGiven,
    ::testing::Values(
        // In the class's own file whoever writes `far.store` most likely means a Box.
        holds("written on a parameter in the file of the class",
              kBox + "\n\ndef put(far, x):\n    far.store = x\n", "", "box.py:Box.go", "candidate"),
        // `store = Field()`: what an object has by that name a framework may say.
        holds("what the body of the class gives",
              "class Box:\n    store = Store()\n\n    def go(self):\n        self.store.open()\n",
              "def put(far, x):\n    far.store = x\n", "box.py:Box.go", "candidate"),
        given_in_the_body("by a parameter that may be anything", "def put(far: typing.Any, x):"),
        given_in_the_body("which an import calls otherwise", "def put(far: Dynamic, x):"),
        given_in_the_body("by one of a type that the caller says", "def put(far: T, x):"),
        given_in_the_body("by one of several classes, which have a name", "def put(far: Some, x):"),
        given_in_the_body("by one of whatever class has such a member", "def put(far: Has, x):"),
        given_in_the_body("by one of a class that is not here",
                          "def put(far: typing.Text, x):", "certain"),
        holds("a class beside the one that writes", kBox,
              "class Low(Box):\n    def put(self, x):\n        self.store = x\n\n\n"
              "class Tall(Box):\n    def go(self):\n        self.store.open()\n",
              "more.py:Tall.go"),
        holds("a class above it", kBox,
              "class Tall(Box):\n    def go(self):\n        self.store.open()\n\n\n"
              "class Low(Tall):\n    def put(self, x):\n        self.store = x\n",
              "more.py:Tall.go", "candidate"),
        holds("a class that one below shares with it", kBox,
              "class Low(Box):\n    def put(self, x):\n        self.store = x\n\n\n"
              "class Tall(Box):\n    def go(self):\n        self.store.open()\n\n\n"
              "class Both(Tall, Low):\n    pass\n",
              "more.py:Tall.go", "candidate"),
        holds("an object of the class beside", kBox,
              "class Low(Box):\n    def put(self, x):\n        self.store = x\n\n\n"
              "class Tall(Box):\n    pass\n\n\ndef go(far: Tall):\n    far.store.open()\n",
              "more.py:go")));

/// The same of a parameter whose annotation more.py imports from kinds.py, which has `text`.
EdgeCase by_an_imported(const char* what, const std::string& text, const std::string& annotation,
                        const std::string& expected = "candidate") {
    auto out = given_in_the_body(what, "def put(far: " + annotation + ", x):", expected);
    out.files["kinds.py"] = "import typing\n\nimport box\nfrom store import Other\n\n\n" + text;
    out.files["more.py"] = "import kinds\nfrom kinds import Kind\n" + out.files["more.py"];
    return out;
}

INSTANTIATE_TEST_SUITE_P(
    ByAnImportedName, PythonGiven,
    ::testing::Values(
        by_an_imported("that the caller says", "Kind = typing.TypeVar(\"Kind\")\n", "Kind"),
        by_an_imported("of its module", "Kind = typing.TypeVar(\"Kind\")\n", "kinds.Kind"),
        by_an_imported("of several classes", "Kind = Other | box.Box\n", "Kind"),
        by_an_imported("that a type statement makes", "type Kind = box.Box\n", "Kind"),
        by_an_imported("of the class", "Kind = box.Box\n", "Kind"),
        by_an_imported("that is a class of its own", "class Kind:\n    pass\n", "Kind",
                       "certain")));

// The shape of django/test/testcases.py, django/test/client.py and two files of Django's tests.
Files django() {
    return {{"django/__init__.py", ""},
            {"django/test/__init__.py", "from django.test.client import Client\n"
                                        "from django.test.testcases import TestCase\n"},
            {"django/test/client.py",
             "class ClientMixin:\n    def force_login(self, user):\n        return user\n\n\n"
             "class Client(ClientMixin):\n    def request(self, response):\n"
             "        response.client = self\n        return response\n"},
            {"django/test/testcases.py",
             "import unittest\n\nfrom django.test.client import Client\n\n\n"
             "class SimpleTestCase(unittest.TestCase):\n    client_class = Client\n\n"
             "    @classmethod\n    def _pre_setup(cls):\n"
             "        cls.client = cls.client_class()\n\n\n"
             "class TestCase(SimpleTestCase):\n    pass\n"},
            {"tests/models.py", "class Issue:\n    pass\n"},
            {"tests/admin.py", "from django.test import TestCase\n\n\nclass AdminTests(TestCase):\n"
                               "    def setUp(self):\n        self.client.force_login(1)\n"},
            {"tests/views.py",
             "from django.test import TestCase\n\nfrom tests.models import Issue\n\n\n"
             "class Resetting:\n    def force_login(self, user):\n        return 2\n\n\n"
             "class ViewTests(TestCase):\n    def setUp(self):\n        self.client = Resetting()\n"
             "        self.client.force_login(1)\n        issue = Issue()\n"
             "        issue.client = 3\n"}};
}

INSTANTIATE_TEST_SUITE_P(
    OfDjangosTests, PythonGiven,
    ::testing::Values(
        EdgeCase{"a test logs its client in", django(), "tests/admin.py:AdminTests.setUp",
                 "django/test/client.py:ClientMixin.force_login", "certain"},
        EdgeCase{"and not another test's", django(), "tests/admin.py:AdminTests.setUp",
                 "tests/views.py:Resetting.force_login", "none"},
        // `_pre_setup` gives it one too, and nobody says which comes last.
        EdgeCase{"one that has another client", django(), "tests/views.py:ViewTests.setUp",
                 "tests/views.py:Resetting.force_login", "candidate"}));

} // namespace
