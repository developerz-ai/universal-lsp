// Python with annotations (plugins/python/plugin.lua `types`): annotated
// parameters, returns and assignments, classes constructed by a call, `self`
// in methods — and what must stay unknown: decorated members, a name a
// lambda or comprehension rebinds, a name assigned two types.
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

const std::string kRepo = "class Store:\n"
                          "    def get(self, key: str) -> str:\n"
                          "        return key\n"
                          "\n"
                          "class Repo:\n"
                          "    limit: int = 10\n"
                          "\n"
                          "    def __init__(self, store: Store) -> None:\n"
                          "        self.store = store\n"
                          "        self.count: int = 0\n"
                          "\n"
                          "    def find(self, id: str) -> Store:\n"
                          "        return self.store\n"
                          "\n"
                          "def make() -> Repo:\n"
                          "    return Repo(Store())\n"
                          "\n"
                          "repo = make()\n"
                          "found = repo.find('a')\n"
                          "value = found.get('k')\n"
                          "n = repo.count\n"
                          "cap = repo.limit\n"
                          "made = Store()\n";

TEST(TypesPython, AnnotationsTypeCallsMembersAndSelf) {
    const auto in = test::infer_text("python", kRepo);
    EXPECT_EQ(test::type_at(in, kRepo, "repo ="), "Repo");
    EXPECT_EQ(test::type_at(in, kRepo, "found ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "value ="), "str");
    EXPECT_EQ(test::type_at(in, kRepo, "n ="), "int");
    EXPECT_EQ(test::type_at(in, kRepo, "cap ="), "int");
    EXPECT_EQ(test::type_at(in, kRepo, "made ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "self.store\n", 5), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "find(self", 5), "Repo");
    EXPECT_EQ(test::type_at(in, kRepo, "make()"), "() -> Repo");
    EXPECT_EQ(in.types->error_count(), 0U);
}

// `seen[key] = 1` writes an element: `seen` and `key` keep their types, nothing is declared.
TEST(TypesPython, AnElementWriteDeclaresNoName) {
    const std::string text = "key = Store()\nseen = {}\nseen[key] = 1\nkept = key\n";
    const auto in = test::infer_text("python", kRepo + text);
    EXPECT_EQ(test::type_at(in, kRepo + text, "kept ="), "Store");
}

TEST(TypesPython, LiteralsHaveTheirBuiltinTypes) {
    const std::string text = "a = 1\nb = 1.5\nc = 's'\nd = True\ne = None\nf = [1, 2]\n"
                             "g = a < 2\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "int");
    EXPECT_EQ(test::type_at(in, text, "b ="), "float");
    EXPECT_EQ(test::type_at(in, text, "c ="), "str");
    EXPECT_EQ(test::type_at(in, text, "d ="), "bool");
    EXPECT_EQ(test::type_at(in, text, "e ="), "None");
    EXPECT_EQ(test::type_at(in, text, "f ="), "list[int]");
    EXPECT_EQ(test::type_at(in, text, "g ="), "<none>"); // `<` may be overloaded
}

TEST(TypesPython, ABoundMethodCallSkipsSelf) {
    const std::string text = "class C:\n"
                             "    def pick(self, x, y):\n"
                             "        return x\n"
                             "got = C().pick(1, 's')\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "got ="), "int");
}

TEST(TypesPython, AnEarlierUnknownBaseCanOverrideALaterMethod) {
    const std::string text = "from other import External\n"
                             "class Local:\n    def run(self) -> int: return 1\n"
                             "class Uncertain(External, Local): pass\n"
                             "class Certain(Local, External): pass\n"
                             "def use(unknown: Uncertain, certain: Certain):\n"
                             "    unknown_result = unknown.run()\n"
                             "    certain_result = certain.run()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "unknown_result"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "certain_result"), "int");
}

TEST(TypesPython, MetaclassKeywordIsNotAPositionalBase) {
    const std::string text = "class Root:\n    def get(self) -> int: return 1\n"
                             "class Base(Root): pass\n"
                             "class Child(Base, metaclass=type): pass\n"
                             "result = Child().get()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "int");
}

TEST(TypesPython, AComprehensionEvaluatesItsFirstIterableOutsideItsOwnScope) {
    const std::string text = "class Repo:\n    def items(self) -> list[int]: return [1]\n"
                             "repo = Repo()\n"
                             "items = [repo for repo in repo.items() for child in repo.items()]\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "repo in repo.items", 8), "Repo");
    EXPECT_EQ(test::type_at(in, text, "child in repo.items", 9), "<none>");
    EXPECT_EQ(test::type_at(in, text, "[repo for", 1), "<none>");
}

TEST(TypesPython, LaterComprehensionTargetsShadowOuterNamesInTheWholeInnerScope) {
    const std::string text = "x = 1\n"
                             "result = [y for y in [0] if x for x in [x]]\n"
                             "first = [x for x in (x,)]\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "if x", 3), "<none>");
    EXPECT_EQ(test::type_at(in, text, "in [x]", 4), "<none>");
    EXPECT_EQ(test::type_at(in, text, "in (x,", 4), "int");
}

TEST(TypesPython, AnAsyncFunctionReturnsACoroutine) {
    const std::string text = "class Store:\n"
                             "    pass\n"
                             "async def make() -> Store:\n"
                             "    return Store()\n"
                             "async def main() -> None:\n"
                             "    v = make()\n"
                             "    w = await make()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "v ="), "Coroutine[Store]");
    EXPECT_EQ(test::type_at(in, text, "w ="), "Store");
}

TEST(TypesPython, AnAsyncGeneratorIsNotACoroutine) {
    const std::string text = "async def values():\n    yield 1\n"
                             "async def main() -> None:\n    stream = values()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "stream ="), "<none>");
}

TEST(TypesPython, AGeneratorLambdaDoesNotMakeItsEnclosingCoroutineAGenerator) {
    const std::string text = "async def values():\n"
                             "    make = lambda: (yield 1)\n"
                             "    return 2\n"
                             "result = values()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "Coroutine[int]");
}

TEST(TypesPython, NestedDefaultsAreEvaluatedInTheEnclosingFunction) {
    const std::string text = "def outer():\n"
                             "    def inner(x=(yield 1)): pass\n"
                             "    return 2\n"
                             "nested_default = outer()\n"
                             "def outer_lambda():\n"
                             "    make = lambda x=(yield 1): x\n"
                             "    return 2\n"
                             "lambda_default = outer_lambda()\n"
                             "def plain():\n"
                             "    def inner(): yield 1\n"
                             "    return 2\n"
                             "body_only = plain()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "nested_default ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "lambda_default ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "body_only ="), "int");
}

TEST(TypesPython, LocalClassesInDifferentFunctionsHaveSeparateMembers) {
    const std::string text = "class Base:\n"
                             "    def get(self) -> int: return 1\n"
                             "def first():\n"
                             "    class C:\n"
                             "        def get(self) -> str: return 'first'\n"
                             "    first_result = C().get()\n"
                             "def second():\n"
                             "    class C(Base): pass\n"
                             "    inherited_result = C().get()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "first_result ="), "str");
    EXPECT_EQ(test::type_at(in, text, "inherited_result ="), "int");
}

TEST(TypesPython, AwaitingANonCoroutineIsUnknown) {
    const std::string text = "async def f():\n    result = await 1\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "<none>");
}

TEST(TypesPython, ComplexLiteralsAndOverloadableComparisons) {
    const std::string text =
        "a = 1j\nb = 1.5J\nc = 1\nd = x == 0\ne = x is None\nf = k in s\ng = x is y == z\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "complex");
    EXPECT_EQ(test::type_at(in, text, "b ="), "complex");
    EXPECT_EQ(test::type_at(in, text, "c ="), "int");
    EXPECT_EQ(test::type_at(in, text, "d ="), "<none>"); // `==` may be overloaded (NumPy)
    EXPECT_EQ(test::type_at(in, text, "e ="), "bool");
    EXPECT_EQ(test::type_at(in, text, "f ="), "bool");
    EXPECT_EQ(test::type_at(in, text, "g ="), "<none>");
}

TEST(TypesPython, BytesLiteralsAreBytes) {
    const std::string text = "a = b'x'\nb = B\"x\" b'y'\nc = rb'\\d'\nd = f'{a}'\nr = r'x'\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "bytes");
    EXPECT_EQ(test::type_at(in, text, "b ="), "bytes");
    EXPECT_EQ(test::type_at(in, text, "c ="), "bytes");
    EXPECT_EQ(test::type_at(in, text, "d ="), "str");
    EXPECT_EQ(test::type_at(in, text, "r ="), "str");
}

TEST(TypesPython, OptionalUnionAndGenericAnnotations) {
    const std::string text = "from typing import Optional, Union\n"
                             "class Store:\n"
                             "    def get(self) -> int:\n"
                             "        return 1\n"
                             "def f(a: Optional[Store], b: Union[int, str], c: int | None,\n"
                             "      d: list[Store], e: 'Store', g: dict[str, int]) -> None:\n"
                             "    got = a.get()\n"
                             "    first = d[0]\n"
                             "    pass\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "a: Opt"), "Store | None");
    EXPECT_EQ(test::type_at(in, text, "b: Union"), "int | str");
    EXPECT_EQ(test::type_at(in, text, "c: int"), "int | None");
    EXPECT_EQ(test::type_at(in, text, "d: list"), "list[Store]");
    EXPECT_EQ(test::type_at(in, text, "e: 'Store'"), "Store");
    EXPECT_EQ(test::type_at(in, text, "g: dict"), "dict[str, int]");
    EXPECT_EQ(test::type_at(in, text, "got ="), "int");
    EXPECT_EQ(test::type_at(in, text, "first ="), "Store");
}

TEST(TypesPython, DecoratedMembersAreUnknown) {
    const std::string text = "class Box:\n"
                             "    @swap\n"
                             "    def size(self) -> int:\n"
                             "        return 1\n"
                             "    @staticmethod\n"
                             "    @swap\n"
                             "    def make(first, x: int) -> 'Box':\n"
                             "        return Box()\n"
                             "b = Box()\n"
                             "s = b.size()\n"
                             "t = Box.make(1, 2)\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "s ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "t ="), "<none>") << "swap decides, under staticmethod";
    EXPECT_EQ(test::type_at(in, text, "x: int"), "int");
}

// `classmethod`, `staticmethod` and `property` say how a function is reached, not what it
// gives; `abstractmethod`, `override` and `final` beside them say nothing of either.
TEST(TypesPython, ABuiltinDecoratorKeepsWhatIsDeclared) {
    const std::string text = "class Box:\n"
                             "    @property\n"
                             "    def size(self) -> int: return 1\n"
                             "    @size.setter\n"
                             "    def size(self, to: int): self.n = to\n"
                             "    @staticmethod\n"
                             "    def make(x: int) -> 'Box': return Box()\n"
                             "    @classmethod\n"
                             "    @abc.abstractmethod\n"
                             "    def open(cls, path: str) -> 'Box': return cls()\n"
                             "    @classmethod\n"
                             "    def guess(cls): return cls()\n"
                             "b = Box()\n"
                             "s = b.size\n"
                             "t = Box.make(1)\n"
                             "u = Box.open('a')\n"
                             "v = Box.guess()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "s ="), "int");
    EXPECT_EQ(test::type_at(in, text, "t ="), "Box");
    EXPECT_EQ(test::type_at(in, text, "x: int"), "int") << "a static method has no receiver";
    EXPECT_EQ(test::type_at(in, text, "u ="), "Box");
    EXPECT_EQ(test::type_at(in, text, "v ="), "<none>") << "a subclass's makes a subclass";
    const auto f = test::extract("python", text);
    std::map<std::string, std::string> stored;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        stored[std::string(f.str(f.defs.name[d]))] += f.str(f.defs.type[d]);
    }
    EXPECT_EQ(stored["make"], "Box");
    EXPECT_EQ(stored["open"], "Box");
    EXPECT_EQ(stored["guess"], "");
    EXPECT_EQ(stored["size"], "") << "`b.size()` calls what it holds";
}

TEST(TypesPython, LambdasAndComprehensionsNeverReadAnOuterName) {
    const std::string text = "x = 1\n"
                             "f = lambda x: x\n"
                             "s = 'outer'\n"
                             "names = [s.upper() for s in items]\n"
                             "after = s\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "x: x", 3), "<none>");
    EXPECT_EQ(test::type_at(in, text, "s.upper"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "after ="), "str");
}

TEST(TypesPython, ANameAssignedTwoTypesIsUnknown) {
    const std::string text = "def g(c: bool) -> None:\n"
                             "    v = 1\n"
                             "    if c:\n"
                             "        v = 'a'\n"
                             "    w = v\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "w ="), "<none>");
}

TEST(TypesPython, AFunctionLocalNeverLeaksIntoAnotherFunction) {
    const std::string text = "def a() -> None:\n"
                             "    tmp = 1\n"
                             "def b() -> None:\n"
                             "    tmp = 'two'\n"
                             "    t = tmp\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "t ="), "str");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesPython, OnlyPipeExpressionsAreUnionAnnotations) {
    const std::string text = "def f(sum: A + B, either: A | B): pass\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "sum:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "either:"), "A | B");
}

TEST(TypesPython, TheBodySeesAnAnnotatedSelf) {
    const std::string text = "class C:\n    def clone(self: 'C'):\n        return self\n"
                             "result = C().clone()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "C");
}

TEST(TypesPython, AnnotatedAsyncGeneratorsReturnTheIterator) {
    const std::string text = "async def values() -> AsyncIterator[int]:\n    yield 1\n"
                             "result = values()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "AsyncIterator[int]");
}

TEST(TypesPython, AGeneratorCompletionValueDoesNotTypeTheCall) {
    const std::string text = "def values():\n    yield 1\n    return 2\n"
                             "plain_result = values()\n"
                             "def typed() -> Iterator[int]:\n    yield 1\n    return 2\n"
                             "typed_result = typed()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "plain_result ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "typed_result ="), "Iterator[int]");
}

TEST(TypesPython, ConstructorFollowsProvenNewResultInsteadOfCalleeName) {
    const std::string text = "class Other: pass\n"
                             "class C:\n    def __new__(cls) -> Other: return Other()\n"
                             "result = C()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "Other");
}

// `import pkg.sub` binds `pkg`, `from pkg import f` binds `f`: a class of another
// name an import spells is still that class. One an import binds is not, until
// the class statement runs: from there on the name is the class again.
TEST(TypesPython, AnImportRebindsOnlyTheNameItBinds) {
    const std::string text = "import pkg.sub\nfrom lib import thing\nimport other as Store\n"
                             "early = Store()\n"
                             "class sub: pass\nclass lib: pass\nclass Store: pass\n"
                             "made = sub()\nfrom_lib = lib()\nstore = Store()\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "made ="), "sub");
    EXPECT_EQ(test::type_at(in, text, "from_lib ="), "lib");
    EXPECT_EQ(test::type_at(in, text, "early ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "store ="), "Store");
}

// A class the name is bound again after, or one that may not run, is not
// what the name is past its statement.
TEST(TypesPython, AClassBoundAgainLaterIsNotTheName) {
    for (const std::string text :
         {"class Store: pass\nimport other as Store\nstore = Store()\n",
          "import other as Store\nclass Store: pass\nStore = make()\nstore = Store()\n",
          "import other as Store\nif flag:\n    class Store: pass\nstore = Store()\n"}) {
        SCOPED_TRACE(text);
        const auto in = test::infer_text("python", text);
        EXPECT_EQ(test::type_at(in, text, "store ="), "<none>");
    }
}

// A class or def under try, except, else, finally, with, for or while may not
// run: with the name bound elsewhere too, the name is neither. Bound nowhere
// else, the class is still the name.
TEST(TypesPython, AConditionalStatementDoesNotRebindAName) {
    const std::vector<std::string> blocks = {
        "try:\n    pass\nexcept E:\n    @\n",
        "try:\n    @\nexcept E:\n    pass\n",
        "try:\n    pass\nexcept E:\n    pass\nelse:\n    @\n",
        "try:\n    pass\nfinally:\n    @\n",
        "with ctx:\n    @\n",
        "for i in xs:\n    @\n",
        "while flag:\n    @\n",
        "if flag:\n    pass\nelse:\n    @\n",
    };
    const auto fill = [](std::string block, const std::string& statement) {
        return block.replace(block.find('@'), 1, statement);
    };
    for (const auto& block : blocks) {
        for (const auto& [statement, binding] : std::vector<std::pair<std::string, std::string>>{
                 {"class Store: pass", "import other as Store\n"},
                 {"class Store: pass", "Store = make()\n"},
                 {"def Store() -> int: return 1", "import other as Store\n"}}) {
            const auto text = binding + fill(block, statement) + "store = Store()\n";
            SCOPED_TRACE(text);
            const auto in = test::infer_text("python", text);
            EXPECT_EQ(test::type_at(in, text, "store ="), "<none>");
        }
        const auto alone = fill(block, "class Store: pass") + "store = Store()\n";
        SCOPED_TRACE(alone);
        const auto in = test::infer_text("python", alone);
        EXPECT_EQ(test::type_at(in, alone, "store ="), "Store");
    }
}

} // namespace
