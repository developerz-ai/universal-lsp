// Every use of a name is accounted for: listed by the index (a reference
// site, certain or guessed) or reported as unexplained, and nothing that means
// something else is either. The tables state what the code means, not which
// half finds it, so they stay true as plugins learn to record more.
#include "name_uses_fixture.hpp"

#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct Case {
    std::string name;
    Files files;
    std::string symbol;
    /// `path:line`, 1-based: every use of the symbol but its definition.
    std::vector<std::string> uses;
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.name;
}

class NameUsesOf : public NameUses, public testing::WithParamInterface<Case> {};

TEST_P(NameUsesOf, AreListedOrReportedAndNothingElseIs) {
    const Case& c = GetParam();
    load(c.files);
    auto found = listed(c.symbol);
    found.merge(unexplained(c.symbol));
    EXPECT_EQ(found, std::set<std::string>(c.uses.begin(), c.uses.end()));
}

const std::vector<Case> cases{
    {"PythonConstant",
     {{"app/conf.py", "LIMIT = 10\n\n\ndef top():\n    return LIMIT\n"},
      {"app/use.py", "from app.conf import LIMIT\n\n\ndef f(x=LIMIT):\n    return x < LIMIT\n"},
      {"app/other.py", "LIMIT = 3\n\n\ndef g(LIMIT):\n    return LIMIT\n"}},
     "app/conf.py:LIMIT",
     {"app/conf.py:5", "app/use.py:1", "app/use.py:4", "app/use.py:5"}},
    {"PythonFunctionBesideOutsideNamesakes",
     {{"app/io.py", "def load(path):\n    return path\n"},
      {"app/use.py", "import json\nimport subprocess\nfrom app import io\nfrom app.io import load\n"
                     "\n\ndef f(handle):\n"
                     "    json.load(handle)  # load it\n"
                     "    table = {\"x\": load}\n"
                     "    return io.load(handle), table\n"},
      {"app/alone.py", "import json\n\n\ndef load_all():\n    return json.load(open(\"load\"))\n"}},
     "app/io.py:load",
     {"app/use.py:4", "app/use.py:9", "app/use.py:10"}},
    {"PythonAttributeOfItsOwnClass",
     {{"app/pool.py", "class Pool:\n    size = 4\n\n    def full(self, n):\n"
                      "        return n >= self.size\n"},
      {"app/box.py", "class Box:\n    def __init__(self, size):\n        self.size = size\n\n"
                     "    def area(self):\n        return self.size * self.size\n"}},
     "Pool.size",
     {"app/pool.py:5"}},
    {"PythonFunctionInAFunction",
     {{"app/views.py",
       "def first():\n    def view(r):\n        return r\n    return wrap(view)\n\n\n"
       "def second(view):\n    return wrap(view)\n\n\n"
       "TABLE = [view]\n"},
      {"app/use.py", "from app.other import view\n\nview(1)\n"}},
     "app/views.py:first.view",
     {"app/views.py:4"}},
    {"KotlinPrivateOfItsFile",
     {{"shop/Nonce.kt", "package shop\nprivate val logger = 1\nfun near() = logger\n"},
      {"shop/Use.kt", "package shop\nclass Config { var logger = 0 }\n"
                      "fun install(block: Config.() -> Unit) {}\n"
                      "fun setup() = install { logger = 2 }\n"
                      "fun other() = open { logger = 3 }\n"}},
     "shop/Nonce.kt:logger",
     {"shop/Nonce.kt:3"}},
    {"KotlinMemberInALambdaOfItsClass",
     {{"shop/Box.kt", "package shop\nclass Box { fun put(name: String) {} }\nclass Headers\n"
                      "fun Headers.put(name: String, value: Int) {}\n"
                      "fun box(block: Box.() -> Unit) {}\n"},
      {"shop/Use.kt", "package shop\nfun use() = box { put(\"x\") }\n"}},
     "Box.put",
     {"shop/Use.kt:2"}},
    {"KotlinExtensionNotCalledInALambda",
     {{"shop/Box.kt", "package shop\nclass Box { fun put(name: String) {} }\nclass Headers\n"
                      "fun Headers.put(name: String, value: Int) {}\n"
                      "fun box(block: Box.() -> Unit) {}\n"},
      {"shop/Use.kt", "package shop\nfun use() = box { put(\"x\") }\n"}},
     "Headers.put",
     {}},
    {"TypeScriptFunctionAsAValue",
     {{"src/price.ts", "export function price(n: number) {\n  return n;\n}\n"},
      {"src/use.ts", "import { price } from './price';\n"
                     "const table = { price: 1, run: price };\n"
                     "export const cheap = (price: number) => price < 2;\n"
                     "console.log(table.price, 'the price');\n"}},
     "src/price.ts:price",
     {"src/use.ts:1", "src/use.ts:2"}},
    // Line 4 is an import under another name (NameUses::aliases), as `import { price as cost }` is.
    {"TypeScriptModuleLoadedInTheCode",
     {{"src/price.ts", "export function price(n: number) {\n  return n;\n}\n"},
      {"src/late.ts", "export async function late() {\n"
                      "  const m = await import('./price');\n"
                      "  const { price } = await import('./price');\n"
                      "  const { price: cost } = await import('./price');\n"
                      "  return m.price(1) + price(2) + cost(3);\n}\n"
                      "export const data = { price: 1 };\n"
                      "export const { price } = data;\n"}},
     "src/price.ts:price",
     {"src/late.ts:3", "src/late.ts:5"}},
    // Line 4 of use.ts has a candidate edge: nothing says what `load` returns. Line 11 has
    // none, and a value of a type is refused what is private to another.
    {"TypeScriptPrivateMember",
     {{"src/cart.ts", "export class Cart {\n  private total = 1;\n  more(other: Cart) {\n"
                      "    return this.total + other.total;\n  }\n}\n"},
      {"src/use.ts", "import { load } from './load';\nexport function show(old: any) {\n"
                     "  const page = load();\n  const total = page.total;\n"
                     "  const next = {\n    total,\n  };\n"
                     "  return next.total + (page as any).total;\n}\n"
                     "export const last = (old: any) => old.total;\n"
                     "export const typed = (page: Page) => page.total;\n"}},
     "Cart.total",
     {"src/cart.ts:4", "src/use.ts:4", "src/use.ts:8", "src/use.ts:10"}},
    {"LuaLocalBesideAMemberAndALabelOfItsName",
     {{"src/till.lua", "local shut = 1\ngoto shut\n::shut::\n"
                       "local till = { shut = 2 }\n"
                       "return till.shut + shut, other.shut\n"},
      {"src/keys.lua", "return { shut = 3 }\n"}},
     "shut",
     {"src/till.lua:5"}},
    {"JavaPrivateField",
     {{"src/Cart.java", "class Cart {\n  private int total;\n  class Line {\n"
                        "    int part() { return total; }\n  }\n}\n"},
      {"src/Use.java", "class Use {\n  int show(Page page) {\n    return page.total;\n  }\n}\n"}},
     "Cart.total",
     {"src/Cart.java:4"}},
    {"VueComponentUsesAModule",
     {{"src/price.ts", "export function format(n: number) {\n  return n;\n}\n"},
      {"src/App.vue", "<template>\n  <p>the format</p>\n</template>\n<script lang=\"ts\">\n"
                      "import { format } from './price';\n"
                      "export default { methods: { show() { return format(1); } } };\n"
                      "</script>\n"}},
     "src/price.ts:format",
     {"src/App.vue:5", "src/App.vue:6"}},
    {"ErbViewCallsAHelper",
     {{"app/helpers/price_helper.rb", "module PriceHelper\n  def cents(n)\n    n\n  end\nend\n"},
      {"app/views/show.html.erb", "<p>cents</p>\n<%= cents(1) %>\n"}},
     "PriceHelper#cents",
     {"app/views/show.html.erb:2"}},
    {"GoConstant",
     {{"go.mod", "module example.com/shop\n\ngo 1.22\n"},
      {"conf/conf.go", "package conf\n\nconst Limit = 10\n\nfunc Under(n int) bool {\n"
                       "\treturn n < Limit\n}\n"},
      {"main.go", "package main\n\nimport (\n\t\"fmt\"\n\n\t\"example.com/shop/conf\"\n)\n\n"
                  "type opts struct{ Limit int }\n\nfunc main() {\n"
                  "\tfmt.Println(conf.Limit)\n}\n"}},
     "conf/conf.go:Limit",
     {"conf/conf.go:6", "main.go:12"}},
    {"RustConstantAndItsNamesake",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub mod conf;\npub mod other;\n\npub fn f() -> usize {\n"
                     "    conf::LIMIT + std::usize::MAX\n}\n"},
      {"src/conf.rs", "pub const LIMIT: usize = 10;\n\npub fn under(n: usize) -> bool {\n"
                      "    n < LIMIT\n}\n"},
      {"src/other.rs", "pub const LIMIT: usize = 3;\n"}},
     "src/conf.rs:LIMIT",
     {"src/lib.rs:5", "src/conf.rs:4"}},
    // A type's name is a variable's only as an argument: `Grid<ROWS>` of the function's own.
    {"RustTypeBesideAConstParameter",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub mod till;\n\npub struct Grid<const N: usize>;\n\n"
                     "pub const ROWS: usize = 3;\n\npub fn wide() -> Grid<ROWS> {\n    Grid\n}\n\n"
                     "pub fn any<const ROWS: usize>() -> Grid<ROWS> {\n    Grid\n}\n"},
      {"src/till.rs", "use {crate::{ROWS}};\n\npub fn f() -> usize {\n    ROWS\n}\n"}},
     "src/lib.rs:ROWS",
     {"src/lib.rs:7", "src/till.rs:1", "src/till.rs:4"}},
    {"CMacroAndAFunctionTable",
     {{"src/op.h", "#define LIMIT 10\nint run(int n);\n#define TWICE(x) run(run(x))\n"},
      {"src/op.c", "#include \"op.h\"\nint run(int n) { return n < LIMIT; }\n"
                   "struct ops { int (*run)(int); };\n"
                   "static struct ops table = { .run = run };\n"
                   "int go(struct ops *o) { return o->run(1); }\n"}},
     "src/op.c:run",
     {"src/op.h:3", "src/op.c:4"}},
    {"CppTemplateItsSpecializationAndAReturnType",
     {{"src/ref.hpp", "namespace shop {\n"
                      "template <class T> struct Ref { typedef const T& type; };\n"
                      "template <class T> struct Ref<T&> { typedef T& type; };\n"
                      "template <class T>\nauto make(T t) -> Ref<T> {\n  return {};\n}\n"
                      "template <class T>\nusing R = typename ::shop::Ref<T>::type;\n}\n"}},
     "shop::Ref",
     {"src/ref.hpp:3", "src/ref.hpp:5", "src/ref.hpp:9"}},
    {"CppTemplateNamedInItsSpecializationAndAQualifier",
     {{"src/ref.hpp", "namespace shop {\n"
                      "template <class T> struct Refer { static T get(); typedef T* iterator; };\n"
                      "template <class T> struct Refer<const T> {\n"
                      "  static T get() { return Refer<T>::get(); }\n};\n"
                      "typedef Refer<int> Ints;\n"
                      "auto first(int n) -> Ints::iterator { return nullptr; }\n}\n"}},
     "shop::Refer",
     {"src/ref.hpp:3", "src/ref.hpp:4", "src/ref.hpp:6"}},
    {"CppTypeAliasBeforeAQualifier",
     {{"src/ref.hpp", "namespace shop {\nstruct Ints { typedef int* iterator; };\n"
                      "auto first(int n) -> Ints::iterator { return nullptr; }\n}\n"}},
     "shop::Ints",
     {"src/ref.hpp:3"}},
    {"CppOverloadIsAnotherFunction",
     {{"src/run.cpp", "namespace shop {\nint run_all(int a) { return a; }\n"
                      "int run_all(int a, int b) { return a + b; }\n}\n"}},
     "shop::run_all",
     {}},
    {"JavaField",
     {{"src/shop/Pool.java", "package shop;\n\nclass Pool {\n  int size = 4;\n\n"
                             "  boolean full(int n) {\n    return n >= size;\n  }\n}\n"},
      {"src/shop/Box.java", "package shop;\n\nclass Box {\n  int size = 1;\n\n"
                            "  int twice() {\n    return size * 2;\n  }\n}\n"}},
     "Pool.size",
     {"src/shop/Pool.java:7"}},
    // What a receiver's type does not rule out: a wrapper, a bound parameter, an alias.
    {"RustMethodThroughAWrapper",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub mod cart;\npub mod till;\n"},
      {"src/cart.rs", "pub struct Cart;\nimpl Cart {\n    pub fn settle_all(&self) {}\n}\n"},
      {"src/till.rs",
       "use crate::cart::Cart;\nuse std::sync::{Arc, Weak};\n\n"
       "pub fn a(cart: Arc<Cart>) {\n    cart.settle_all();\n}\n\n"
       "pub fn b(cart: Weak<Cart>) {\n    let Some(cart) = cart.upgrade() else { return };\n"
       "    cart.settle_all();\n}\n\n"
       "pub fn c<T: AsRef<Cart>>(cart: T) {\n    cart.settle_all();\n}\n\n"
       "pub fn d(names: Vec<String>) {\n    names.settle_all();\n}\n"}},
     "Cart.settle_all",
     {"src/till.rs:5", "src/till.rs:10", "src/till.rs:14"}},
    {"RustModulePathsAndAnImportInOneFunction",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub mod till;\n\npub fn link_all() {}\n"},
      {"src/till.rs", "pub fn a() {\n    super::link_all();\n}\n\n"
                      "mod inner {\n    use std::os::link_all;\n\n    pub fn b() {\n"
                      "        link_all();\n    }\n}\n"}},
     "src/lib.rs:link_all",
     {"src/till.rs:2"}},
    {"TypeScriptGlobalOfADeclaredModule",
     {{"types/bun.d.ts",
       "declare module \"bun\" {\n  interface Server {\n    stop(): void;\n  }\n}\n"},
      {"src/a.ts", "export function run(s: Bun.Server) {\n  s.stop();\n}\n"},
      {"src/b.ts", "import * as http from \"node:http\";\n"
                   "export function run(s: http.Server, t: Deno.Server, u: Server) {}\n"}},
     "types/bun.d.ts:Server",
     {"src/a.ts:1"}},
    {"PythonImportInAnotherFunction",
     {{"app/till.py", "def link_all():\n    return 1\n\n\n"
                      "def a():\n    from os import link_all\n    return link_all()\n\n\n"
                      "def b():\n    return [link_all]\n"}},
     "app/till.py:link_all",
     {"app/till.py:11"}},
    {"RustFunctionOfATypeParameter",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs",
       "pub struct Till;\n\nimpl Till {\n    pub fn open_new() -> Till { Till }\n}\n\n"
       "pub fn a<T: Default>() {\n    T::open_new();\n    String::open_new();\n}\n"}},
     "Till.open_new",
     {"src/lib.rs:8"}},
    {"CppFunctionOfATemplateParameter",
     {{"src/till.hpp",
       "namespace shop {\nstruct Till { static void open_new(int); };\n"
       "template <class TillLike>\nvoid make() {\n  TillLike::open_new(1);\n}\n}\n"}},
     "shop::Till::open_new",
     {"src/till.hpp:5"}},
    {"RustMethodInAMacro",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub struct Till;\nimpl Till {\n    pub fn open_new(&self) {}\n}\n\n"
                     "till_test!(first, |mut till: Till| {\n    till.open_new();\n});\n"}},
     "Till.open_new",
     {"src/lib.rs:7"}},
    {"JavaMethodCalledBesideAVariableOfItsName",
     {{"src/main/java/com/shop/Sum.java", "package com.shop;\n\nclass Sum {\n"
                                          "  int total() { return 1; }\n  int twice() {\n"
                                          "    int total = total();\n    return total * 2;\n"
                                          "  }\n}\n"}},
     "Sum.total",
     {"src/main/java/com/shop/Sum.java:6"}},
    {"RubyMethodCalledBesideAVariableOfItsName",
     {{"test/till_spec.rb",
       "describe 'till' do\n  def tills(list)\n    list\n  end\n\n"
       "  it 'opens' do\n    tills = tills([1])\n    tills.first\n  end\nend\n"}},
     "tills",
     {"test/till_spec.rb:7"}},
    {"RubyMethodOfAModuleThroughSelf",
     {{"lib/req.rb", "class Req\n  module Helpers\n    def query\n      1\n    end\n\n"
                     "    def get\n      query = self.query\n      query + 1\n    end\n  end\n\n"
                     "  include Helpers\nend\n"},
      {"lib/use.rb", "def go\n  req = Req.new\n  req.query\nend\n"}},
     "Req::Helpers::query",
     {"lib/req.rb:8", "lib/use.rb:3"}},
    {"JavaStaticImport",
     {{"src/main/java/com/shop/Util.java", "package com.shop;\n\nfinal class Util {\n"
                                           "  static String quoted(String s) { return s; }\n}\n"},
      {"src/main/java/com/shop/Use.java",
       "package com.shop;\n\nimport static com.shop.Util.quoted;\n\nclass Use {\n"
       "  String go() { return quoted(\"a\"); }\n}\n"}},
     "Util.quoted",
     {"src/main/java/com/shop/Use.java:3", "src/main/java/com/shop/Use.java:6"}},
    {"RustFieldShorthand",
     {{"Cargo.toml", "[package]\nname = \"shop\"\n"},
      {"src/lib.rs", "pub struct Till { drawer: u8 }\n\npub fn a() -> Till {\n"
                     "    let drawer = 3;\n    Till { drawer }\n}\n\n"
                     "pub fn b(till: Till) -> u8 {\n    let Till { drawer } = till;\n"
                     "    drawer\n}\n"}},
     "Till.drawer",
     {"src/lib.rs:5", "src/lib.rs:9"}},
    {"TypeScriptFunctionInACallback",
     {{"src/till.test.ts", "describe('till', () => {\n"
                           "  const failing = () => {\n    throw new Error('no');\n  };\n"
                           "  app.use('/a', timeout(10, failing));\n});\n"}},
     "failing",
     {"src/till.test.ts:5"}},
    {"TypeScriptFieldThroughAnAlias",
     {{"src/types.ts", "export interface Tag {\n  itemProp?: string;\n}\n"
                       "export type Props = Tag & { key?: string };\n"},
      {"src/use.ts", "import type { Props } from './types';\n"
                     "export const f = (props: Props) => {\n  return props?.itemProp;\n};\n"}},
     "Tag.itemProp",
     {"src/use.ts:3"}},
    // Its last period is no `here.link_all`.
    {"CallUnderACommentThatIsASentence",
     {{"src/till.ts", "export function link_all() {}\n"},
      {"src/late.vue", "<script lang=\"ts\">\nimport { link_all } from './till';\n"
                       "// We link them all here.\nlink_all();\n/* And there. */\n"
                       "link_all();\n</script>\n"}},
     "link_all",
     {"src/late.vue:2", "src/late.vue:4", "src/late.vue:6"}},
    {"CppTypeUnderACommentThatIsASentence",
     {{"src/ref.hpp", "namespace shop {\ntemplate <class T> struct Refer { T t; };\n"
                      "template <class T>\nauto make(T t) {\n  // It is built here.\n"
                      "  Refer<T> made;\n  return made;\n}\n}\n"}},
     "shop::Refer",
     {"src/ref.hpp:6"}},
    {"PythonFieldSetByAKeywordOfItsClass",
     {{"app/views.py", "class Reset:\n    login_backend = None\n\n    @classmethod\n"
                       "    def as_view(cls, **values):\n        return values\n"},
      {"app/urls.py", "import other\nfrom app import views\n\n"
                      "A = views.Reset.as_view(login_backend=1)\n"
                      "B = views.Reset.objects.create(\n    login_backend=(\n        2\n    )\n)\n"
                      "C = other.start(login_backend=3)\n"}},
     "Reset.login_backend",
     {"app/urls.py:4", "app/urls.py:6"}},
    {"GoEmbeddedType",
     {{"go.mod", "module example.com/shop\n\ngo 1.21\n"},
      {"till.go", "package shop\n\ntype Till struct{ Count int }\n\n"
                  "type Shop struct {\n\tTill\n}\n\n"
                  "func Go(s *Shop) int { return s.Till.Count }\n\n"
                  "func Make() Shop {\n\treturn Shop{\n\t\tTill: pick(),\n\t}\n}\n\n"
                  "func pick() Till { return Till{Count: 1} }\n"}},
     "Till",
     {"till.go:6", "till.go:9", "till.go:13", "till.go:17"}},
    {"GoPackageOfAVersionedModule",
     {{"go.mod", "module example.com/shop/v2\n\ngo 1.21\n"},
      {"till.go", "package shop\n\nfunc OpenTill() int { return 1 }\n"},
      {"web/use.go", "package web\n\nimport \"example.com/shop/v2\"\n\n"
                     "func Go() int { return shop.OpenTill() }\n"}},
     "OpenTill",
     {"web/use.go:5"}},
    {"GoMethodOnAVariableOfThePackage",
     {{"go.mod", "module example.com/shop\n\ngo 1.21\n"},
      {"till.go", "package shop\n\ntype Till struct{}\n\nfunc (t *Till) Shut() {}\n"},
      {"vars.go", "package shop\n\nimport \"example.com/other\"\n\n"
                  "var drawer = other.Pick()\n"},
      {"use.go", "package shop\n\nfunc Go() { drawer.Shut() }\n"}},
     "Till.Shut",
     {"use.go:3"}},
    {"TypeScriptFieldThroughThis",
     {{"src/body.ts", "type Cache = Partial<{ parsed: string }>\n\n"
                      "export class Body {\n  cache: Cache = {}\n  read() {\n"
                      "    return (this.cache.parsed ?\?= 'x')\n  }\n}\n"}},
     "Cache.parsed",
     {"src/body.ts:6"}},
    {"JavaMethodOfAnAnonymousClass",
     {{"src/main/java/com/shop/Make.java",
       "package com.shop;\n\nimport org.other.Source;\n\nclass Make {\n"
       "  Source source() {\n    return new Source() {\n"
       "      @Override public String content() { return \"\"; }\n    };\n  }\n}\n"},
      {"src/main/java/com/shop/Use.java",
       "package com.shop;\n\nimport org.other.Source;\n\nclass Use {\n"
       "  String go(Make m) {\n    Source made = m.source();\n"
       "    return made.content();\n  }\n}\n"}},
     "content",
     {"src/main/java/com/shop/Use.java:8"}},
    {"CppSpecializationBehindAMacro",
     {{"src/ref.hpp", "namespace shop {\n"
                      "template <class T, class E = void> struct Refer { };\n}\n"
                      "SHOP_BEGIN\ntemplate <> struct Refer<int> { };\n"
                      "template <class T> bool f(T) { return sizeof(Refer<T>) > 0; }\n"
                      "SHOP_END\n"}},
     "shop::Refer",
     {"src/ref.hpp:5", "src/ref.hpp:6"}},
    {"PythonNameThroughAStarImport",
     {{"app/till.py", "class Till:\n    def shut_all(self):\n        return 1\n"},
      {"app/made.py", "import other\n\ndrawer = other.pick()\n"},
      {"app/use.py", "from app.made import *\n\ndrawer.shut_all()\n"}},
     "Till.shut_all",
     {"app/use.py:3"}},
    {"PythonSettingGivenAsAKeyword",
     {{"app/conf.py", "TILL_LIMIT = 3\n"},
      {"app/use.py", "from other import override\n\n\n@override(TILL_LIMIT=4)\n"
                     "def f():\n    return 1\n"}},
     "TILL_LIMIT",
     {"app/use.py:4"}},
    {"PythonNameImportedOrElseDefined",
     {{"app/compat.py", "try:\n    from other import Loader\nexcept ImportError:\n"
                        "    class Loader:\n        pass\n\n\ndef load():\n"
                        "    return Loader()\n"},
      {"app/use.py", "from app.compat import Loader\n\nmade = Loader()\n"}},
     "Loader",
     {"app/compat.py:2", "app/compat.py:9", "app/use.py:1", "app/use.py:3"}},
    {"PythonFieldSetThroughASubclass",
     {{"app/user.py", "from other import Model\n\n\nclass User(Model):\n    surname: str\n\n\n"
                      "class Stored(User):\n    secret: str\n\n\n"
                      "MADE = Stored(surname=1, secret=2)\n"}},
     "User.surname",
     {"app/user.py:12"}},
    {"PythonDecoratorOfAModule",
     {{"app/till.py", "def audited(f):\n    return f\n"},
      {"app/use.py", "from app import till\n\n\n@till.audited\ndef a():\n    return 1\n"}},
     "audited",
     {"app/use.py:4"}},
    {"PythonMethodThroughOptional",
     {{"app/cart.py", "class Cart:\n    def settle_all(self):\n        return 1\n"},
      {"app/till.py", "from typing import Optional\n\nfrom app.cart import Cart\n\n\n"
                      "def a(cart: Optional[Cart]):\n    return cart.settle_all()\n\n\n"
                      "def b(cart: \"Cart | None\"):\n    return cart.settle_all()\n"}},
     "Cart.settle_all",
     {"app/till.py:7", "app/till.py:11"}},
    {"GoFieldsAndMapKeys",
     {{"go.mod", "module example.com/shop\n\ngo 1.22\n"},
      {"till.go", "package shop\n\ntype till struct {\n\topenDrawers map[string]int\n}\n\n"
                  "func (t *till) has(name string) bool {\n\t_, ok := t.openDrawers[name]\n"
                  "\treturn ok\n}\n\n"
                  "func make2(o till) till {\n\treturn till{openDrawers: o.openDrawers}\n}\n"}},
     "till.openDrawers",
     {"till.go:8", "till.go:13"}},
    {"GoConstantAsAMapKey",
     {{"go.mod", "module example.com/shop\n\ngo 1.22\n"},
      {"till.go", "package shop\n\nconst cashDrawer = 1\n\n"
                  "var names = map[int]string{\n\tcashDrawer: \"cash\",\n}\n"}},
     "cashDrawer",
     {"till.go:6"}},
    // A builder's chain: the hint is a path through what each call returns.
    {"JavaMethodAtTheEndOfAChain",
     {{"src/shop/Cart.java",
       "package shop;\n\npublic class Cart {\n"
       "  public static Builder builder(String n) { return new Builder(); }\n\n"
       "  public static class Builder {\n"
       "    public Builder addCoupon(Object c) { return this; }\n"
       "    public Cart build() { return new Cart(); }\n  }\n}\n"},
      {"test/shop/CartTest.java", "package shop;\n\nclass CartTest {\n  void t() {\n"
                                  "    Cart c = Cart.builder(\"a\")\n        .addCoupon(null)\n"
                                  "        .build();\n  }\n}\n"}},
     "Cart.Builder.addCoupon",
     {"test/shop/CartTest.java:6"}},
    // The type is a base from outside: what it declares, ours overrides.
    {"JavaMethodThroughAnOutsideBase",
     {{"src/shop/Till.java", "package shop;\n\nimport javax.tools.Filer;\n\n"
                             "class Till implements Filer {\n"
                             "  public Object createSourceFile(String n) { return n; }\n}\n"},
      {"src/shop/Use.java",
       "package shop;\n\nimport javax.tools.Filer;\n\nclass Use {\n"
       "  Object go(Filer filer) {\n    return filer.createSourceFile(\"a\");\n"
       "  }\n}\n"}},
     "Till.createSourceFile",
     {"src/shop/Use.java:7"}},
    // `Shop::Cart`: the module before the name is no value whose type could rule it out.
    {"RubyClassInAModule",
     {{"lib/shop/cart.rb",
       "module Shop\n  class Cart\n    def total\n      1\n    end\n  end\nend\n"},
      {"test/cart_test.rb", "def check\n  a = Shop::Cart.new\n  b = Shop::Cart\n  [a, b]\nend\n"}},
     "Shop::Cart",
     {"test/cart_test.rb:2", "test/cart_test.rb:3"}},
    {"PythonClassNamedInItself",
     {{"app/cart.py", "class Cart:\n    def __eq__(self, o):\n"
                      "        return isinstance(o, Cart) and o.value == self.value\n"}},
     "Cart",
     {"app/cart.py:3"}},
    {"PhpNewInAnotherFile",
     {{"src/User.php", "<?php\nnamespace App;\n\nclass User {}\n"},
      {"src/make.php", "<?php\nnamespace App;\n\nfunction make($User) {\n"
                       "    return new User();\n}\n"}},
     "src/User.php:User",
     {"src/make.php:5"}},
    {"RubySymbolNamesAMethod",
     {{"app/jobs.rb", "class Jobs\n  before_run :check\n\n  def check\n    1\n  end\nend\n"}},
     "Jobs#check",
     {"app/jobs.rb:2"}},
};

INSTANTIATE_TEST_SUITE_P(Languages, NameUsesOf, testing::ValuesIn(cases),
                         [](const auto& tested) { return tested.param.name; });

// One edge covers a function: `json.load` beside `io.load` is no use of ours, and a

} // namespace
} // namespace ulsp::test
