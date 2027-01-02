// Values whose type is another module's: `var f store.Finder`, `repo = store.make()`,
// `new api.Repo()`. A call on one is certain when every step to its class is, in each
// language where an import binds the module (module_names.cpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class ModuleTypes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(ModuleTypes, GiveTheirMembers) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Package `store` beside `use`, the body of app/use.go.
std::map<std::string, std::string> go(const std::string& use,
                                      const std::string& import = "\"example.com/shop/store\"") {
    return {{"go.mod", "module example.com/shop\n\ngo 1.22\n"},
            {"store/store.go",
             "package store\n\ntype Finder interface {\n\tFind(id int) *Item\n}\n\n"
             "type Repo struct {\n\tBase\n\tName string\n}\n\n"
             "func (r *Repo) Find(id int) *Item { return nil }\n\n"
             "type Base struct{}\n\nfunc (b *Base) Close() {}\n\n"
             "type Item struct {\n\tSide int\n}\n\nfunc (i *Item) Area() int { return i.Side }\n\n"
             "func New() (*Repo, error) { return &Repo{}, nil }\n\nvar Shared *Repo\n"},
            {"other/other.go", "package other\n\ntype Other struct{}\n\n"
                               "func (o *Other) Find(id int) {}\n\nfunc (o *Other) Close() {}\n\n"
                               "func (o *Other) Area() {}\n"},
            {"app/use.go", "package app\n\nimport " + import + "\n\n" + use}};
}

const std::string kFind = "store/store.go:Repo.Find";

INSTANTIATE_TEST_SUITE_P(
    Go, ModuleTypes,
    ::testing::Values(
        EdgeCase{"a variable of an interface of another package",
                 go("func Run() {\n\tvar f store.Finder\n\tf.Find(1)\n}\n"), "app/use.go:Run",
                 "store/store.go:Finder.Find", "certain"},
        EdgeCase{"a parameter", go("func Run(r *store.Repo) { r.Find(1) }\n"), "app/use.go:Run",
                 kFind, "certain"},
        EdgeCase{"a parameter named like the package",
                 go("func Run(store *store.Repo) { store.Find(1) }\n"), "app/use.go:Run", kFind,
                 "certain"},
        EdgeCase{"a composite literal", go("func Run() {\n\tr := &store.Repo{}\n\tr.Find(1)\n}\n"),
                 "app/use.go:Run", kFind, "certain"},
        EdgeCase{"a function's result", go("func Run() {\n\tr, _ := store.New()\n\tr.Find(1)\n}\n"),
                 "app/use.go:Run", kFind, "certain"},
        EdgeCase{"what a call on it returns", go("func Run(r *store.Repo) { r.Find(1).Area() }\n"),
                 "app/use.go:Run", "store/store.go:Item.Area", "certain"},
        EdgeCase{"a struct's field",
                 go("type Server struct {\n\trepo *store.Repo\n}\n\nfunc (s *Server) Run() { "
                    "s.repo.Find(1) }\n"),
                 "app/use.go:Server.Run", kFind, "certain"},
        EdgeCase{
            "a method an embedded struct gives",
            go("type Server struct {\n\tstore.Base\n}\n\nfunc (s *Server) Run() { s.Close() }\n"),
            "app/use.go:Server.Run", "store/store.go:Base.Close", "certain"},
        EdgeCase{"a method embedded over there", go("func Run(r *store.Repo) { r.Close() }\n"),
                 "app/use.go:Run", "store/store.go:Base.Close", "certain"},
        EdgeCase{
            "a method an embedded interface asks for",
            go("type Source interface {\n\tstore.Finder\n}\n\nfunc Run(s Source) { s.Find(1) }\n"),
            "app/use.go:Run", "store/store.go:Finder.Find", "certain"},
        EdgeCase{"a variable of the package", go("func Run() { store.Shared.Find(1) }\n"),
                 "app/use.go:Run", kFind, "certain"},
        EdgeCase{"under an alias",
                 go("func Run(r *db.Repo) { r.Find(1) }\n", "db \"example.com/shop/store\""),
                 "app/use.go:Run", kFind, "certain"},
        EdgeCase{"a dot import's names are bare",
                 go("func Run(r *Repo) { r.Find(1) }\n", ". \"example.com/shop/store\""),
                 "app/use.go:Run", kFind, "certain"},
        EdgeCase{"a field of a literal of its type",
                 go("func Run() *store.Item { return &store.Item{Side: 1} }\n"), "app/use.go:Run",
                 "store/store.go:Item.Side", "certain"},
        EdgeCase{"never the one another package has", go("func Run(r *store.Repo) { r.Find(1) }\n"),
                 "app/use.go:Run", "other/other.go:Other.Find", "none"},
        EdgeCase{"a value of no known type stays a guess", go("func Run() { pick().Find(1) }\n"),
                 "app/use.go:Run", kFind, "candidate"}));

// `package chi` of module `example.com/chi/v5`, and a directory not named after its package.
INSTANTIATE_TEST_SUITE_P(
    GoPackages, ModuleTypes,
    ::testing::Values(
        EdgeCase{
            "the module's own package at a major version",
            {{"go.mod", "module example.com/chi/v5\n"},
             {"mux.go",
              "package chi\n\nfunc NewRouter() *Mux { return nil }\n\ntype Mux struct{}\n"},
             {"cmd/main.go",
              "package main\n\nimport \"example.com/chi/v5\"\n\nfunc run() { chi.NewRouter() }\n"}},
            "cmd/main.go:run",
            "mux.go:NewRouter",
            "certain"},
        EdgeCase{"a package called other than its directory",
                 {{"go.mod", "module example.com/shop\n"},
                  {"go-store/a.go", "package store\n\nfunc Open() {}\n"},
                  {"cmd/main.go", "package main\n\nimport \"example.com/shop/go-store\"\n\n"
                                  "func run() { store.Open() }\n"}},
                 "cmd/main.go:run",
                 "go-store/a.go:Open",
                 "certain"}));

std::map<std::string, std::string> python(const std::string& use) {
    return {{"shop/__init__.py", "from .store import Repo as Store, make\nfrom .kinds import *\n"},
            {"shop/store.py", "class Base:\n    def close(self): pass\n\n"
                              "class Repo(Base):\n    limit = 1\n    def find(self): pass\n\n"
                              "def make() -> Repo: return Repo()\n"},
            {"shop/kinds.py", "class Kind:\n    RED = 1\n\ndef _hidden(): pass\n"},
            {"shop/made.py",
             "from shop.store import Repo\n\nclass Maker:\n"
             "    @classmethod\n    def create(cls) -> \"Maker\": return cls()\n"
             "    @classmethod\n    def guess(cls): return cls()\n"
             "    @staticmethod\n    def build() -> Repo: return Repo()\n"
             "    @staticmethod\n    @cached\n    def wrapped() -> Repo: return Repo()\n"
             "    def held(self) -> Repo: return Repo()\n"},
            {"shop/models/__init__.py", "class Model:\n    def save(self): pass\n"},
            {"other.py", "class Other:\n    def find(self): pass\n    def close(self): pass\n"
                         "    def save(self): pass\n"},
            {"use.py", use}};
}

INSTANTIATE_TEST_SUITE_P(
    Python, ModuleTypes,
    ::testing::Values(
        EdgeCase{"a parameter of a class of a module",
                 python("import shop.store as st\ndef run(r: st.Repo): r.find()\n"), "use.py:run",
                 "shop/store.py:Repo.find", "certain"},
        EdgeCase{"made through the module",
                 python("from shop import store\ndef run():\n    r = store.Repo()\n    r.find()\n"),
                 "use.py:run", "shop/store.py:Repo.find", "certain"},
        EdgeCase{"what the module's function returns",
                 python("from shop import store\ndef run():\n    r = store.make()\n    r.find()\n"),
                 "use.py:run", "shop/store.py:Repo.find", "certain"},
        EdgeCase{"through the whole path of the module",
                 python("import shop.store\ndef run(): shop.store.make()\n"), "use.py:run",
                 "shop/store.py:make", "certain"},
        EdgeCase{"a base named through the module",
                 python("from shop import store\nclass Mine(store.Repo):\n    def run(self): "
                        "self.close()\n"),
                 "use.py:Mine.run", "shop/store.py:Base.close", "certain"},
        EdgeCase{"a package's own directory",
                 python("from shop import models\nclass User(models.Model):\n    def run(self): "
                        "self.save()\n"),
                 "use.py:User.run", "shop/models/__init__.py:Model.save", "certain"},
        EdgeCase{"what the package imports, it exports",
                 python("from shop import make\ndef run(): make()\n"), "use.py:run",
                 "shop/store.py:make", "certain"},
        EdgeCase{"under the name it imports it as",
                 python("from shop import Store\ndef run(): return Store()\n"), "use.py:run",
                 "shop/store.py:Repo", "certain"},
        EdgeCase{"what it imports with a star",
                 python("from shop import Kind\ndef run(): return Kind.RED\n"), "use.py:run",
                 "shop/kinds.py:Kind.RED", "certain"},
        EdgeCase{"a star shows no private name",
                 python("from shop import _hidden\ndef run(): _hidden()\n"), "use.py:run",
                 "shop/kinds.py:_hidden", "none"},
        EdgeCase{"a parameter hides the module",
                 python("from shop import store\ndef run(store): store.make()\n"), "use.py:run",
                 "shop/store.py:make", "candidate"},
        EdgeCase{"what a class method says it gives",
                 python("from shop.made import Maker\ndef run():\n    m = Maker.create()\n"
                        "    m.held().find()\n"),
                 "use.py:run", "shop/store.py:Repo.find", "certain"},
        EdgeCase{"and a static method",
                 python("from shop.made import Maker\ndef run(): Maker.build().find()\n"),
                 "use.py:run", "shop/store.py:Repo.find", "certain"},
        EdgeCase{"not one another decorator wraps",
                 python("from shop.made import Maker\ndef run(): Maker.wrapped().find()\n"),
                 "use.py:run", "shop/store.py:Repo.find", "candidate"},
        EdgeCase{"nor one that says nothing: a subclass makes its own",
                 python("from shop.made import Maker\ndef run(): Maker.guess().held()\n"),
                 "use.py:run", "shop/made.py:Maker.held", "candidate"}));

/// A class of App\Http that uses those of App\Http\Curl, whose `run` is `body`.
EdgeCase php(const char* what, const std::string& body, const std::string& to,
             const char* expected = "certain", const std::string& extends = "") {
    return {what,
            {{"src/Http/Curl/Util.php",
              "<?php\nnamespace App\\Http\\Curl;\nclass Util {\n  const MAX = 1;\n"
              "  public static function send() {}\n  public function read() {}\n}\n"
              "function all() {}\n"},
             {"src/Curl/Util.php", "<?php\nnamespace App\\Curl;\nclass Util {\n  const MAX = 2;\n"
                                   "  public static function send() {}\n"
                                   "  public function read() {}\n}\nfunction all() {}\n"},
             {"src/Http/Page.php", "<?php\nnamespace App\\Http;\nuse App\\Curl as C;\nclass Page" +
                                       extends + " {\n  function run" + body + "\n}\n"}},
            "src/Http/Page.php:App\\Http\\Page::run",
            to,
            expected};
}

const std::string kNear = "src/Http/Curl/Util.php:App\\Http\\Curl\\";
const std::string kFar = "src/Curl/Util.php:App\\Curl\\";

INSTANTIATE_TEST_SUITE_P(
    PhpNames, ModuleTypes,
    ::testing::Values(
        php("a class below the namespace", "() { Curl\\Util::send(); }", kNear + "Util::send"),
        php("and none of the name elsewhere", "() { Curl\\Util::send(); }", kFar + "Util::send",
            "none"),
        php("its constant", "() { return Curl\\Util::MAX; }", kNear + "Util::MAX"),
        php("said to be below it", "() { return namespace\\Curl\\Util::MAX; }",
            kNear + "Util::MAX"),
        php("through a namespace's alias", "() { C\\Util::send(); }", kFar + "Util::send"),
        php("made through one", "() { return new C\\Util(); }", kFar + "Util"),
        php("from the global namespace", "() { \\App\\Curl\\Util::send(); }", kFar + "Util::send"),
        php("a parameter's type", "(Curl\\Util $u) { $u->read(); }", kNear + "Util::read"),
        php("a base", "() { $this->read(); }", kFar + "Util::read", "certain", " extends C\\Util"),
        php("a function of a namespace", "() { C\\all(); }", kFar + "all")));

std::map<std::string, std::string> script(const std::string& ext, const std::string& use) {
    return {{"api." + ext, "export class Base { close() {} }\n"
                           "export class Repo extends Base { find() {} }\n"
                           "export function make() { return new Repo() }\n"},
            {"other." + ext, "export class Other { find() {} close() {} }\n"},
            {"use." + ext, use}};
}

/// A test of `package shop`'s Store in Gradle's layout, whose test function is `body`.
EdgeCase kotlin_test(const char* what, const std::string& body, const std::string& to) {
    return {what,
            {{"src/main/kotlin/shop/Store.kt",
              "package shop\n\nclass Store {\n    val size = Size()\n    fun put(n: Int) = this\n"
              "}\n\nclass Size { fun grow() {} }\n\nfun open(): Store = Store()\n"},
             {"src/main/kotlin/other/Other.kt",
              "package other\n\nclass Other { fun put(n: Int) {}\n fun grow() {} }\n"},
             {"src/test/kotlin/shop/StoreTest.kt",
              "package shop\n\nclass StoreTest {\n    private lateinit var store: Store\n" + body +
                  "}\n"}},
            "src/test/kotlin/shop/StoreTest.kt:StoreTest.puts",
            "src/main/kotlin/shop/Store.kt:" + to,
            "certain"};
}

/// A Go test of package shop whose body is `body`.
EdgeCase go_test(const char* what, const std::string& body, const std::string& to,
                 const char* expected) {
    return {what,
            {{"go.mod", "module example.com/shop\n"},
             {"errs/errs.go", "package errs\n\nimport \"github.com/pkg/errors\"\n\n"
                              "var New = errors.New\n"},
             {"shop/a.go", "package shop\n\ntype Fake struct{}\n\nfunc (f *Fake) Logf() {}\n\n"
                           "func New() {}\n\nfunc Gone() {}\n"},
             {"shop/a_test.go", "package shop\n\nimport (\n\t\"testing\"\n\n"
                                "\t\"example.com/shop/errs\"\n)\n\n"
                                "func TestA(t *testing.T) {\n\t" +
                                    body + "\n}\n"}},
            "shop/a_test.go:TestA",
            to,
            expected};
}

// A test reaches its sources by the types of what it holds, in a coroutine's block too.
INSTANTIATE_TEST_SUITE_P(
    TestsToSources, ModuleTypes,
    ::testing::Values(
        kotlin_test("Kotlin: a property set up elsewhere",
                    "    @Test fun puts() { store.put(1) }\n", "Store.put"),
        kotlin_test("Kotlin: what a call on it gives",
                    "    @Test fun puts() { store.put(1).size.grow() }\n", "Size.grow"),
        kotlin_test("Kotlin: in a test's coroutine",
                    "    @Test fun puts() = runTest { store.put(1) }\n", "Store.put"),
        kotlin_test("Kotlin: launched in one",
                    "    @Test fun puts() = runTest { launch { store.put(1) } }\n", "Store.put"),
        kotlin_test("Kotlin: made by a function",
                    "    @Test fun puts() { val made = open()\n        made.put(1) }\n",
                    "Store.put"),
        EdgeCase{
            "Kotlin Multiplatform: a target's test sees its sources and the common ones",
            {{"lib/src/commonMain/kotlin/Store.kt",
              "package shop\n\nclass Store { fun put() {} }\n"},
             {"lib/src/jvmMain/kotlin/Open.kt", "package shop\n\nfun open(): Store = Store()\n"},
             {"lib/src/jvmTest/kotlin/shop/StoreTest.kt",
              "package shop\n\nclass StoreTest { @Test fun puts() { open().put() } }\n"}},
            "lib/src/jvmTest/kotlin/shop/StoreTest.kt:StoreTest.puts",
            "lib/src/commonMain/kotlin/Store.kt:Store.put",
            "certain"},
        EdgeCase{
            "Java: a package's class in the other source set",
            {{"src/main/java/shop/Store.java",
              "package shop;\nclass Store { static Store open() { return null; } void put() {} }"
              "\n"},
             {"src/test/java/shop/StoreTest.java",
              "package shop;\nclass StoreTest { @Test void puts() { Store.open().put(); } }"
              "\n"}},
            "src/test/java/shop/StoreTest.java:StoreTest.puts",
            "src/main/java/shop/Store.java:Store.put",
            "certain"},
        EdgeCase{"two modules share a package: a test means its own module's",
                 {{"a/src/main/kotlin/shop/Store.kt", "package shop\n\nfun open() {}\n"},
                  {"b/src/main/kotlin/shop/Store.kt", "package shop\n\nfun open() {}\n"},
                  {"b/src/test/kotlin/shop/StoreTest.kt",
                   "package shop\n\nclass StoreTest { @Test fun puts() { open() } }\n"}},
                 "b/src/test/kotlin/shop/StoreTest.kt:StoreTest.puts",
                 "b/src/main/kotlin/shop/Store.kt:open",
                 "certain"},
        go_test("a variable of a package holds what is called", "errs.New()", "errs/errs.go:New",
                "certain"),
        go_test("and no other package's function is", "errs.Gone()", "shop/a.go:Gone", "none"),
        go_test("a field of a table's struct, in the function that declares it",
                "tests := []struct{ want int }{{want: 1}}\n\tfor _, tt := range tests {\n"
                "\t\t_ = tt.want\n\t}",
                "shop/a_test.go:TestA.want", "candidate"),
        go_test("a method of the package's type, through a field with the type's name",
                "var o struct{ Fake }\n\to.Fake.Logf()", "shop/a.go:Fake.Logf", "certain"),
        EdgeCase{"Go: a type of another package, embedded, by its name",
                 {{"go.mod", "module example.com/shop\n"},
                  {"fs/fs.go", "package fs\n\ntype FS interface {\n\tOpen(name string)\n}\n"},
                  {"shop/a.go", "package shop\n\nimport \"example.com/shop/fs\"\n\n"
                                "type Mock struct {\n\tfs.FS\n}\n\n"
                                "func (m *Mock) Open(name string) { m.FS.Open(name) }\n"}},
                 "shop/a.go:Mock.Open",
                 "fs/fs.go:FS.Open",
                 "certain"},
        go_test("a type from outside has its own methods", "t.Logf()", "shop/a.go:Fake.Logf",
                "none"),
        EdgeCase{
            "Go: from the package's own test",
            {{"go.mod", "module example.com/shop\n"},
             {"store/store.go", "package store\n\ntype Repo struct{}\n\n"
                                "func (r *Repo) Find() {}\n\nfunc New() *Repo { return nil }\n"},
             {"store/store_test.go", "package store\n\nimport \"testing\"\n\n"
                                     "func TestFind(t *testing.T) { New().Find() }\n"}},
            "store/store_test.go:TestFind",
            "store/store.go:Repo.Find",
            "certain"},
        EdgeCase{
            "Go: from a test outside the package",
            {{"go.mod", "module example.com/shop\n"},
             {"store/store.go", "package store\n\ntype Repo struct{}\n\n"
                                "func (r *Repo) Find() {}\n\nfunc New() *Repo { return nil }\n"},
             {"store/store_test.go",
              "package store_test\n\nimport (\n\t\"testing\"\n\n"
              "\t\"example.com/shop/store\"\n)\n\n"
              "func TestFind(t *testing.T) {\n\tr := store.New()\n\tr.Find()\n}\n"}},
            "store/store_test.go:TestFind",
            "store/store.go:Repo.Find",
            "certain"}));

/// What `body` calls, with the two classes one name holds in turn.
EdgeCase in_turn(const char* what, const std::string& body, const std::string& to,
                 const std::string& expected) {
    return {what,
            {{"use.ts", "class Repo { find() {} }\nclass Other { find() {} }\n"
                        "export function run() {\n" +
                            body + "}\n"}},
            "use.ts:run",
            "use.ts:" + to,
            expected};
}

// A function called where it is written (`(() => { ... })()`) sees the names around it. One
// that is given a value of another class later has no one type, there or anywhere: each
// class is a guess, and neither is certain.
INSTANTIATE_TEST_SUITE_P(
    CalledInPlace, ModuleTypes,
    ::testing::Values(
        in_turn("a name of one class", "  let r = new Repo();\n  (() => { r.find(); })();\n",
                "Repo.find", "certain"),
        in_turn("before the name is given another",
                "  let r = new Repo();\n  (() => { r.find(); })();\n  r = new Other();\n",
                "Repo.find", "candidate"),
        in_turn("what it is given later is no surer",
                "  let r = new Repo();\n  (() => { r.find(); })();\n  r = new Other();\n",
                "Other.find", "candidate"),
        in_turn("a function expression too",
                "  let r = new Repo();\n  (function () { r.find(); })();\n  r = new Other();\n",
                "Repo.find", "candidate"),
        EdgeCase{"the variable is what is called, whatever it holds by then",
                 {{"use.ts", "function first() {}\nfunction second() {}\n"
                             "let step = first;\n(() => { step(); })();\nstep = second;\n"}},
                 "use.ts",
                 "use.ts:step",
                 "certain"},
        EdgeCase{"never the function given to it later",
                 {{"use.ts", "function first() {}\nfunction second() {}\n"
                             "let step = first;\nexport function run() {\n"
                             "  (() => { step(); })();\n  step = second;\n}\n"}},
                 "use.ts:run",
                 "use.ts:step",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    EcmaScript, ModuleTypes,
    ::testing::Values(
        EdgeCase{"TypeScript: a type of a namespace import",
                 script("ts", "import * as api from './api'\n"
                              "export function run(r: api.Repo) { r.find() }\n"),
                 "use.ts:run", "api.ts:Repo.find", "certain"},
        EdgeCase{"TypeScript: made through it",
                 script("ts", "import * as api from './api'\n"
                              "export function run() { const r = new api.Repo(); r.find() }\n"),
                 "use.ts:run", "api.ts:Repo.find", "certain"},
        EdgeCase{"TypeScript: a base named through it",
                 script("ts", "import * as api from './api'\n"
                              "export class Mine extends api.Base { run() { this.close() } }\n"),
                 "use.ts:Mine.run", "api.ts:Base.close", "certain"},
        EdgeCase{"JavaScript: a class made",
                 script("js", "import { Repo } from './api.js'\n"
                              "export function run() { const q = new "
                              "Repo(); q.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: what it inherits",
                 script("js", "import { Repo } from './api.js'\n"
                              "export function run() { new Repo().close() }\n"),
                 "use.js:run", "api.js:Base.close", "certain"},
        EdgeCase{"JavaScript: what a function returns",
                 script("js", "import { make } from './api.js'\n"
                              "export function run() { const q = make(); q.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: a field the constructor sets",
                 script("js", "import { Repo } from './api.js'\nexport class Shop {\n"
                              "  constructor() { this.repo = new Repo() }\n"
                              "  run() { this.repo.find() }\n}\n"),
                 "use.js:Shop.run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: required",
                 {{"api.js", "class Repo { find() {} }\nmodule.exports = { Repo }\n"},
                  {"other.js", "class Other { find() {} }\nmodule.exports = { Other }\n"},
                  {"use.js", "const { Repo } = require('./api')\n"
                             "function run() { const q = new Repo(); q.find() }\n"}},
                 "use.js:run",
                 "api.js:Repo.find",
                 "certain"},
        EdgeCase{"JavaScript: a parameter its comment types",
                 script("js", "import { Repo } from './api.js'\n/** @param {Repo} r */\n"
                              "export function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: and that says which files it is of",
                 script("js", "import { Repo } from './api.js'\n/* all */\n"
                              "/** Of src/*.js, and of '/*'. @param {Repo} r */\n"
                              "export function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: and a string is none, before it",
                 script("js", "import { Repo } from './api.js'\nclass Other { find() {} }\n"
                              "const s = \"/** @param {Other} r\";\n/** @param {Repo} r */\n"
                              "export function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "certain"},
        EdgeCase{"JavaScript: nor in the place of one",
                 script("js", "import { Repo } from './api.js'\n"
                              "const s = \"/** @param {Repo} r\";\n/* note */\n"
                              "export function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "candidate"},
        EdgeCase{"JavaScript: and the one before it, which is another's",
                 script("js", "import { Repo } from './api.js'\n/** @param {Repo} r */\n"
                              "export const a = 1;\n/** Of src/*.js. */\n"
                              "export function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "candidate"},
        EdgeCase{"JavaScript: a type named nowhere in the file is a guess",
                 script("js", "/** @param {Repo} r */\nexport function run(r) { r.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "candidate"},
        EdgeCase{"JavaScript: a name two values share is a guess",
                 script("js",
                        "import { Repo } from './api.js'\nimport { Other } from './other.js'\n"
                        "export function run(a) { let q = new Repo(); if (a) { q = new Other() } "
                        "q.find() }\n"),
                 "use.js:run", "api.js:Repo.find", "candidate"}));

} // namespace
