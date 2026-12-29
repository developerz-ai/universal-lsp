// Lexical type bindings and head modifiers must degrade to unknown, never to a
// wrong answer (spec §6.1, ADR 0010): a call's name, a constant, a keyword or
// the tail of a member chain is not a type, and a keyword inside a body is not
// a modifier of the declaration around it.
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::extract;
using test::find_def;

/// Every binding of `text` as "name: type", in extraction order.
std::vector<std::string> binds(std::string_view language, std::string_view text) {
    const auto f = extract(language, text);
    std::vector<std::string> out;
    for (std::size_t i = 0; i < f.bindings.size(); ++i) {
        out.push_back(std::string(f.str(f.bindings.name[i])) + ": " +
                      std::string(f.str(f.bindings.type[i])));
    }
    return out;
}

bool has(const std::vector<std::string>& v, std::string_view line) {
    return std::ranges::find(v, line) != v.end();
}

using Lines = std::vector<std::string>;

TEST(Bindings, KotlinAnnotationsKeepTheirPackageAndNestedOwner) {
    EXPECT_EQ(binds("kotlin", "fun f(x: acme.Shape, y: acme.Outer.Inner, z: Shape) {}\n"),
              (Lines{"x: acme.Shape", "y: acme.Outer.Inner", "z: Shape"}));
}

TEST(Bindings, GoCallsOnPackagesAreNotTypes) {
    EXPECT_EQ(binds("go", "package p\nfunc port() string {\n\tp := os.Getenv(\"PORT\")\n"
                          "\tname := strings.ToUpper(p)\n\tr := gin.Default()\n"
                          "\t_ = port()\n\treturn name\n}\n"),
              Lines{});
}

TEST(Bindings, GoCompositeLiteralsAreConstructions) {
    const auto b = binds("go", "package p\ntype server struct{}\ntype Circle struct{}\n"
                               "func f() {\n\tc := &Circle{}\n\ts := server{}\n}\n");
    EXPECT_TRUE(has(b, "c: Circle"));
    EXPECT_TRUE(has(b, "s: server"));
    EXPECT_EQ(b.size(), 2U) << ::testing::PrintToString(b);
}

TEST(Bindings, PythonOnlyBindsCapitalizedConstructorCalls) {
    EXPECT_EQ(binds("python", "def load(path):\n    data = os.path.join(path)\n"
                              "    shapes = load(data)\n    MAX = LIMIT()\n"
                              "    region = os.environ.Get()\n    return shapes\n"),
              Lines{});
    EXPECT_EQ(binds("python", "router = APIRouter()\n"), Lines{"router: APIRouter"});
}

TEST(Bindings, AnAnnotationIsNotTheAssignedName) {
    const auto b = binds("python", "def f():\n    x: Base = Derived()\n");
    EXPECT_FALSE(has(b, "Base: Derived")) << ::testing::PrintToString(b);
    EXPECT_TRUE(has(b, "x: Base"));
}

TEST(Bindings, AnArrayOrAUnionIsNotItsFirstType) {
    EXPECT_EQ(binds("typescript", "function f(a: Foo[], b: Foo | Bar, c: Foo<X>[],\n"
                                  "  d: Foo\n    | Bar, e: Foo | null | Bar) {}\n"),
              Lines{});
    // A comment before the bracket or the bar changes nothing.
    EXPECT_EQ(binds("typescript",
                    "function f(a: Foo /* items */ [], b: Foo /* one */ | /* or */ Bar,\n"
                    "  c: Foo<X> /* items */ [], d: ns.Foo [], e: Foo[\"key\"]) {}\n"),
              Lines{});
    EXPECT_EQ(binds("typescript", "function f(a: Foo | null[], b: Foo | null | undefined []) {}\n"),
              Lines{});
    EXPECT_EQ(binds("typescript", "function f(a: Foo, b: Foo | null, c: Foo<X> | undefined) {}\n"),
              (Lines{"a: Foo", "b: Foo", "c: Foo"}));
}

// `ns.Foo` is no `Foo`, which another module may have too.
TEST(Bindings, ATypeOfAModuleIsNamedWithIt) {
    EXPECT_EQ(binds("typescript", "function f(a: ns.Foo, b: ns.Foo | null, c: ns.Foo<X>,\n"
                                  "  d: ns.low.Foo, e: ns.Foo[]) {}\n"),
              (Lines{"a: ns.Foo", "b: ns.Foo", "c: ns.Foo", "d: ns.low.Foo"}));
}

// What a vararg is spelled as is each of its elements; the name holds an array.
TEST(Bindings, AVarargIsNotItsElementsType) {
    EXPECT_EQ(binds("kotlin", "fun f(vararg a: Foo, b: Foo) {}\n"), Lines{"b: Foo"});
    EXPECT_EQ(binds("java", "class A { void f(Foo... a, Foo b) {} }\n"), Lines{"b: Foo"});
    EXPECT_EQ(binds("go", "package p\nfunc f(b Foo, a ...Foo) {}\n"), Lines{"b: Foo"});
    EXPECT_EQ(binds("php", "<?php function f(Foo $b, Foo ...$a) {}\n"), Lines{"$b: Foo"});
    EXPECT_EQ(binds("python", "def f(b: Foo, *a: Foo, **c: Foo): pass\n"), Lines{"b: Foo"});
}

TEST(Bindings, RubyConstantsAndMethodCallsAreNotTypes) {
    EXPECT_EQ(binds("ruby", "def f\n  api_key = ENV[\"API_KEY\"]\n"
                            "  region = ENV.fetch(\"REGION\", \"us\")\n  name = full_name\nend\n"),
              Lines{});
    EXPECT_TRUE(has(binds("ruby", "def f\n  u = User.new\n  u.save\nend\n"), "u: User"));
    EXPECT_TRUE(has(binds("ruby", "def f\n  c = Shapes::Circle.new\nend\n"), "c: Shapes::Circle"));
}

TEST(Bindings, JavaScriptBindsNewOnly) {
    EXPECT_EQ(binds("javascript", "let total = helper(1);\nconst app = express();\n"), Lines{});
    EXPECT_TRUE(has(binds("javascript", "const s = new Store();\n"), "s: Store"));
}

TEST(Bindings, TypeScriptMemberChainsAreNotTypes) {
    EXPECT_EQ(binds("typescript", "async function f() {\n"
                                  "  const rows = await db.select().from(users);\n"
                                  "  const xs = Array.from(rows);\n}\n"),
              Lines{});
    EXPECT_TRUE(has(binds("typescript", "const c = new Circle(1);\n"), "c: Circle"));
}

TEST(Bindings, TypeArgumentsDoNotHideTheConstructedType) {
    EXPECT_EQ(binds("typescript", "const m = new Map<string, () => number[]>();\n"),
              Lines{"m: Map"});
    EXPECT_EQ(binds("typescript", "const s = new Set<Array<string>>(rows);\n"), Lines{"s: Set"});
    EXPECT_EQ(binds("typescript", "const lt = new Foo < 3;\n"), Lines{});
    // A quoted bracket is not a type argument's.
    EXPECT_EQ(binds("typescript", "const q = new Set<\"<\">();\n"), Lines{"q: Set"});
    EXPECT_EQ(binds("typescript", "const r = new Map<'>', number>();\n"), Lines{"r: Map"});
}

TEST(Bindings, RustPathsMacrosVariantsAndKeywordsAreNotTypes) {
    EXPECT_EQ(binds("rust", "fn main() {\n    let port = env::var(\"PORT\");\n"
                            "    let build = env!(\"BUILD\");\n    let _ = router();\n"
                            "    let o = Some(1);\n    let total = map.values().sum();\n"
                            "    let x = match o { _ => 1 };\n"
                            "    let h = std::collections::HashMap::new();\n}\n"),
              Lines{});
    const auto b = binds("rust", "fn main() {\n    let mut m = HashMap::new();\n"
                                 "    let p = Point { x: 1 };\n}\n");
    EXPECT_TRUE(has(b, "m: HashMap"));
    EXPECT_TRUE(has(b, "p: Point"));
}

// Kept as `Self` it named a type no file declares, and what was called on the value looked like
// another's: "no other use".
TEST(Bindings, SelfIsTheTypeAroundIt) {
    EXPECT_EQ(binds("rust", "impl Row {\n    fn read() -> u8 { let r = Self { n: 1 }; 1 }\n"
                            "    fn of(o: Self) {}\n}\nimpl Port for db::Tab { fn t(o: Self) {} }\n"
                            "trait Shape { fn s(o: Self); }\n"),
              (Lines{"r: Row", "o: Row", "o: Tab", "o: Shape"}));
    EXPECT_EQ(binds("swift", "class Row {\n    func c(o: Self) {}\n}\n"
                             "extension Tab {\n    func c(o: Self) {}\n}\n"),
              (Lines{"o: Row", "o: Tab"}));
    EXPECT_EQ(binds("python", "class Row:\n    def a(self, o: Self): pass\n"), (Lines{"o: Row"}));
    EXPECT_EQ(binds("python", "def a(o: Self): pass\n"), Lines{}) << "of no type";
}

TEST(Bindings, LuaRequireIsNotAType) {
    EXPECT_EQ(binds("lua", "local json = require(\"json\")\nlocal n = helper()\n"), Lines{});
    EXPECT_TRUE(has(binds("lua", "local s = Store.new()\n"), "s: Store"));
}

TEST(Bindings, CFunctionResultsAreNotTypes) {
    const auto b = binds("c", "typedef struct config { const char* host; } config;\n"
                              "config load(void) {\n    config c;\n"
                              "    c.host = getenv(\"HOST\");\n    return c;\n}\n"
                              "int main(void) {\n    config c = load();\n    return 0;\n}\n");
    EXPECT_FALSE(has(b, "host: getenv")) << ::testing::PrintToString(b);
    EXPECT_FALSE(has(b, "c: load")) << ::testing::PrintToString(b);
    EXPECT_TRUE(has(b, "c: config"));
}

// `$this->repo = $repo` takes the type of the `$repo` the assignment sees: a
// sibling method's `Wrong $repo` is another variable.
TEST(Bindings, AFieldIsNotTypedFromASiblingMethodsParameter) {
    const auto b = binds("php", "<?php\nclass A {\n"
                                "  function other(Wrong $repo) {}\n"
                                "  function __construct($repo) { $this->repo = $repo; }\n"
                                "  function set(Repo $repo) { $this->repo = $repo; }\n"
                                "}\n");
    EXPECT_FALSE(has(b, "repo: Wrong")) << ::testing::PrintToString(b);
    EXPECT_TRUE(has(b, "repo: Repo")) << ::testing::PrintToString(b);
}

// A PHP function does not see file-level variables: `$repo` in the
// constructor is its parameter, not the global `new Wrong()`.
TEST(Bindings, AFieldIsNotTypedFromAFileLevelVariable) {
    const auto b = binds("php", "<?php\n$repo = new Wrong();\nclass A {\n"
                                "  function __construct($repo) { $this->repo = $repo; }\n"
                                "}\n");
    EXPECT_FALSE(has(b, "repo: Wrong")) << ::testing::PrintToString(b);
}

TEST(Bindings, ASwiftExtensionsPropertyIsNotFileWide) {
    const auto scopes = [](std::string_view text) {
        const auto f = extract("swift", text);
        Lines out;
        for (std::size_t i = 0; i < f.bindings.size(); ++i) {
            const auto scope = f.bindings.scope[i];
            out.push_back(std::string(f.str(f.bindings.name[i])) + " in " +
                          (scope == extract::kNone
                               ? "the file"
                               : std::string(f.str(f.defs.qualified_name[scope]))));
        }
        return out;
    };
    EXPECT_EQ(scopes("struct Circle {}\nextension Circle { var label: Label { Label() } }\n"),
              Lines{"label in Circle"});
    // The type is declared in another file: no scope here to bind it in.
    EXPECT_EQ(scopes("extension Circle { var label: Label { Label() } }\n"), Lines{});
    EXPECT_EQ(scopes("var label: Label = make()\n"), Lines{"label in the file"});
}

TEST(Bindings, ADeclaredTypeWinsOverItsInitializers) {
    EXPECT_EQ(binds("java", "class A {\n  void f() {\n    Shape s = new Circle();\n"
                            "    Repo<User> r = new JpaRepo<User>();\n"
                            "    var c = new Circle();\n  }\n}\n"),
              (Lines{"s: Shape", "r: Repo", "c: Circle"}));
}

TEST(Bindings, GenericConstructionsBindTheirType) {
    EXPECT_EQ(binds("kotlin", "fun f() {\n  val r = Repo<User>()\n  val ok = a < b\n}\n"),
              Lines{"r: Repo"});
    EXPECT_EQ(binds("swift", "func f() {\n  let r = Repo<User>()\n}\n"), Lines{"r: Repo"});
}

/// The receiver of the call to `name`.
std::string receiver_of(std::string_view language, std::string_view text, std::string_view name) {
    const auto f = extract(language, text);
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        if (f.str(f.refs.name[i]) == name) {
            return std::string(f.str(f.refs.receiver[i]));
        }
    }
    return "no such reference";
}

TEST(Bindings, ANullableCSharpDeclarationBindsItsType) {
    EXPECT_EQ(
        binds("csharp", "class A { Store? _store; void F(List<Item>? items, Shape? s) {} }\n"),
        (Lines{"_store: Store", "items: List", "s: Shape"}));
    // A choice after a type test declares nothing.
    EXPECT_EQ(
        binds("csharp", "class A { int F(object o, int a, int b) => o is Circle ? a : b; }\n"),
        binds("csharp", "class A { int F(object o, int a, int b) => 1; }\n"));
}

TEST(Bindings, AJavaPatternBindsItsType) {
    EXPECT_EQ(binds("java", "class A {\n  boolean f(Object o) {\n"
                            "    return o instanceof Circle c && c.round();\n  }\n}\n"),
              (Lines{"o: Object", "c: Circle"}));
}

TEST(Receivers, AConstructedValueIsItsType) {
    EXPECT_EQ(receiver_of("kotlin", "fun f() { Circle(1.0).area() }\n", "area"), "Circle");
    EXPECT_EQ(receiver_of("kotlin", "fun f() { Repo<User>(a, g(b)).find() }\n", "find"), "Repo");
    EXPECT_EQ(receiver_of("swift", "func f() { Circle(radius: 1).area() }\n", "area"), "Circle");
    EXPECT_EQ(receiver_of("python", "Circle(1).area()\n", "area"), "Circle");
    EXPECT_EQ(receiver_of("java", "class A { void f() { new Repo<User>().find(); } }\n", "find"),
              "Repo");
    // A call, a constant and another value's member are no types.
    EXPECT_EQ(receiver_of("kotlin", "fun f() { make(1).area() }\n", "area"), "?");
    EXPECT_EQ(receiver_of("kotlin", "fun f() { MAX(1).area() }\n", "area"), "?");
    EXPECT_EQ(receiver_of("kotlin", "fun f() { geo.Circle(1).area() }\n", "area"), "?");
    // Calling a type constructs nothing in Java.
    EXPECT_EQ(receiver_of("java", "class A { void f() { Circle(1).area(); } }\n", "area"), "?");
}

TEST(Receivers, ACommentEndingInAWordAndADotIsNoReceiver) {
    EXPECT_EQ(receiver_of("ruby", "def f\n  # Asks the store.\n  audit(1)\nend\n", "audit"), "");
    EXPECT_EQ(
        receiver_of("java",
                    "class A { void f() {\n  // Asks it.\n  // The store.\n\n  audit(1);\n} }\n",
                    "audit"),
        "");
    // A chain over lines is one, with a comment in it or not.
    EXPECT_EQ(receiver_of("java", "class A { void f() { store.\n  audit(1); } }\n", "audit"),
              "store");
    EXPECT_EQ(receiver_of("java", "class A { void f() { store.\n  // Asks it.\n  audit(1); } }\n",
                          "audit"),
              "store");
}

// `// Asks it.` above `store.audit(1)`: the full stop is the comment's, and the receiver
// is read as it is below any other line, in every language.
TEST(Receivers, ACommentAboveHidesNoReceiver) {
    struct Case {
        std::string_view language;
        std::string_view head;
        std::string_view comment; // what one starts with
        std::string_view call;
        std::string_view tail;
        std::string_view receiver = "store";
    };

    const std::vector<Case> cases{
        {"javascript", "function f() {\n", "//", "store.audit(1);", "}\n"},
        {"typescript", "function f() {\n", "//", "store.audit(1);", "}\n"},
        {"tsx", "function f() {\n", "//", "store.audit(1);", "}\n"},
        {"python", "def f():\n", "    #", "    store.audit(1)", ""},
        {"go", "package p\nfunc f() {\n", "//", "store.audit(1)", "}\n"},
        {"rust", "fn f() {\n", "//", "store.audit(1);", "}\n"},
        {"rust", "fn f() {\n", "//", "Store::audit(1);", "}\n", "Store"},
        {"rust", "fn f() {\n", "///", "store.audit(1);", "}\n"},
        {"rust", "fn f() {\n", "//", "::store::audit(1);", "}\n", "::store"},
        {"java", "class A { void f() {\n", "//", "store.audit(1);", "} }\n"},
        {"kotlin", "fun f() {\n", "//", "store.audit(1)", "}\n"},
        {"swift", "func f() {\n", "//", "store.audit(1)", "}\n"},
        {"csharp", "class A { void F() {\n", "//", "store.audit(1);", "} }\n"},
        {"cpp", "void f() {\n", "//", "store.audit(1);", "}\n"},
        {"cpp", "void f() {\n", "//", "store->audit(1);", "}\n"},
        {"cpp", "void f() {\n", "//", "Store::audit(1);", "}\n", "Store"},
        {"c", "void f(void) {\n", "//", "store->audit(1);", "}\n"},
        {"ruby", "def f\n", "#", "store.audit(1)", "end\n"},
        {"php", "<?php function f() {\n", "//", "$store->audit(1);", "}\n", "$store"},
        {"lua", "function f()\n", "--", "store:audit(1)", "end\n"},
        {"elixir", "def f do\n", "#", "Store.audit(1)", "end\n", "Store"},
    };
    for (const auto& c : cases) {
        for (const std::string_view text : {" Asks it", " Asks it.", " Asks: this.\n"}) {
            const auto source = std::string(c.head) + std::string(c.comment) + std::string(text) +
                                "\n" + std::string(c.call) + "\n" + std::string(c.tail);
            SCOPED_TRACE(std::string(c.language) + ":\n" + source);
            EXPECT_EQ(receiver_of(c.language, source, "audit"), c.receiver);
        }
    }
}

TEST(Receivers, PhpNullsafeAccessIsAnAccess) {
    EXPECT_EQ(receiver_of("php", "<?php\n$repo?->find(1);\n", "find"), "$repo");
    EXPECT_EQ(receiver_of("php", "<?php\n$this?->repo?->find(1);\n", "find"), "repo");
    EXPECT_EQ(receiver_of("php", "<?php\n$a?->b->find(1);\n", "find"), "$a?->b");
    EXPECT_EQ(receiver_of("php", "<?php\n$repo->find(1);\n", "find"), "$repo");
}

TEST(Bindings, JavaCallsOnClassesAreNotTypes) {
    const auto b = binds("java", "class A {\n  void f() {\n"
                                 "    String region = System.getenv(\"R\");\n"
                                 "    Foo foo = new Foo();\n  }\n}\n");
    EXPECT_FALSE(has(b, "region: getenv")) << ::testing::PrintToString(b);
    EXPECT_TRUE(has(b, "region: String"));
    EXPECT_TRUE(has(b, "foo: Foo"));
}

// The C# plugin declares `Foo x` declarations (#142): the old hard-coded check
// spelled the language `c_sharp`, matched nothing, and bound no C# local.
TEST(Bindings, CSharpDeclarationsBindTheirType) {
    const auto b = binds("csharp", "class A {\n  void F() {\n"
                                   "    Repo repo = Make();\n    repo.Find();\n  }\n}\n");
    EXPECT_TRUE(has(b, "repo: Repo")) << ::testing::PrintToString(b);
}

TEST(HeadModifiers, KeywordsInsideABodyDoNotModifyTheDeclaration) {
    const auto f = extract("c", "typedef struct { const char* host; static int n; } config;\n"
                                "static const int limit = 3;\n");
    const auto config = find_def(f, "config");
    ASSERT_NE(config, extract::kNone);
    EXPECT_EQ(f.defs.modifiers[config], extract::modifier::typedef_);
}

TEST(Linkage, AnonymousNamespacesAndStaticFunctionsAreFileLocal) {
    const auto f = extract("cpp", "namespace app {\nnamespace {\nbool hidden() { return true; }\n"
                                  "class Impl {};\n}\nstatic int counted() { return 1; }\n"
                                  "int shown() { return 0; }\n"
                                  "class S { static int member() { return 2; } };\n}\n");
    for (const auto* name : {"app::hidden", "app::Impl", "app::counted"}) {
        const auto d = find_def(f, name);
        ASSERT_NE(d, extract::kNone) << name;
        EXPECT_EQ(f.defs.visibility[d], extract::Visibility::file) << name;
    }
    for (const auto* name : {"app", "app::shown", "app::S", "app::S::member"}) {
        const auto d = find_def(f, name);
        ASSERT_NE(d, extract::kNone) << name;
        EXPECT_NE(f.defs.visibility[d], extract::Visibility::file) << name;
    }
}

TEST(HeadModifiers, TheDeclarationsOwnSpecifiersStillCount) {
    const auto f = extract("c", "static int add(const int a) { return a; }\n");
    const auto add = find_def(f, "add");
    ASSERT_NE(add, extract::kNone);
    EXPECT_EQ(f.defs.modifiers[add], extract::modifier::static_);
}

} // namespace
