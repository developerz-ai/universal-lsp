// Projects for random saves (random_saves.hpp) whose files are joined by what neither of two
// names in the other: a test framework, an autoloader, a package of two languages, a module
// between them. And names that look as if they joined, and do not.
#ifndef ULSP_TESTS_ANALYSIS_JOINED_PROJECTS_HPP
#define ULSP_TESTS_ANALYSIS_JOINED_PROJECTS_HPP

#include "fresh_graph.hpp"

namespace ulsp::analysis::test {

/// Names that a test framework joins, over files that import what it hands and take it from the
/// nearest of several; and a C++ definition that writes a type another way than its header.
inline const Project kFrameworks{
    {"base.hpp", "struct Base {\n  int count();\n  int left_ = 0;\n};\n"},
    {"conftest.py", "import pytest\nfrom shop import Store\n\n@pytest.fixture\ndef store():\n"
                    "    return Store()\n\n@pytest.fixture(autouse=True)\ndef clean(): ...\n"},
    {"given.py", "import pytest\nfrom shop import Till\n\n@pytest.fixture(name=\"store\")\n"
                 "def make_store():\n    yield Till()\n\n@pytest.fixture\n"
                 "def ready(store): ...\n"},
    {"put.cpp",
     "#include \"put.hpp\"\nint put(Row r) { return 1; }\nint go() { return put(2); }\n"},
    {"put.hpp", "int put(shop::Row r);\nint put(int n);\n"},
    {"shop.py", "class Store:\n    def save(self): ...\n\nclass Till:\n    def save(self): ...\n"},
    {"till.hpp", "#include \"base.hpp\"\nstruct Till : Base {\n  int open_till(int n);\n};\n"},
    {"till_test.cpp", "#include \"till.hpp\"\nTEST_F(Till, Opens) {\n  open_till(count());\n}\n"
                      "TEST(Till, Reads) {\n  open_till(left_);\n}\n"},
    {"unit/conftest.py", "from given import make_store\nfrom conftest import clean\n"},
    {"unit/test_a.py", "def test_total(store):\n    store.save()\n\nclass TestAll:\n"
                       "    def test_ready(self, ready, store):\n        store.save()\n"}};

/// Where a constant is loaded from is what files elsewhere say, by being there and by a string
/// in one: the application, a root it sets, an engine, a gem.
inline const Project kAutoloads{
    {"Gemfile", "gem 'stripe'\ngem 'till', path: 'parts/till'\ngem 'order'\n"},
    {"config/application.rb", "module Shop\n  class Application\n    config.autoload_lib(ignore: "
                              "%w[tasks])\n    config.autoload_paths << 'extras'\n  end\nend\n"},
    {"config/initializers/inflections.rb", "inflect.acronym 'HTTP'\ninflect.acronym 'API'\n"},
    {"app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\nend\n"},
    {"app/models/customer.rb", "class Customer < ApplicationRecord\n  has_many :http_calls\n  "
                               "belongs_to :till, class_name: 'Till::Drawer'\nend\n"},
    {"app/models/customer/note.rb", "class Customer\n  class Note\n  end\nend\n"},
    {"app/models/http_call.rb",
     "class HTTPCall < ApplicationRecord\n  belongs_to :customer\nend\n"},
    {"app/services/stripe/sync.rb", "module Stripe\n  class Sync\n    def run\n      Customer.new\n"
                                    "      Order.new\n    end\n  end\nend\n"},
    {"app/services/count.rb", "class Count\n  def run\n    Customer.new\n    HTTPCall.new\n    "
                              "Order.new\n    Till::Drawer.new\n  end\nend\n"},
    {"lib/order.rb", "class Order\nend\n"},
    {"lib/tasks/order.rb", "class Order\nend\n"},
    {"lib/other.rb", "module Other\n  class Order\n  end\n  class Customer\n  end\n  class "
                     "HTTPCall\n  end\nend\n"},
    {"parts/till/till.gemspec", "Gem::Specification.new do |s|\n  s.name = 'till'\nend\n"},
    {"parts/till/app/models/till/drawer.rb",
     "module Till\n  class Drawer < ApplicationRecord\n    has_many :customers\n  end\nend\n"},
    {"parts/till/app/models/customer.rb", "class Customer\nend\n"}};

/// Modules that a file has through another one: loaded where the code runs, whole behind a name,
/// by what a callback of it is given, by a key of an object; and two of each name, so that an
/// import which moves gives another.
inline const Project kModules{
    {"src/cmd.ts", "export class Item {\n  go() {}\n  kids: Item[] = [];\n}\n"
                   "export function boot(n: number) { return n; }\n"
                   "export const wrapped = wrap(boot);\nexport interface Deps {\n"
                   "  load: (id: string) => Item;\n  item: Item;\n}\n"},
    {"src/cmd2.ts", "export class Item {\n  go() {}\n  kids: Item[] = [];\n}\n"
                    "export function boot(n: number) { return n; }\n"
                    "export const wrapped = 1;\nexport interface Deps {\n"
                    "  load: (id: string) => Item;\n  item: Item;\n}\n"},
    {"src/all.ts", "export * as cmd from './cmd';\nexport { boot as start } from './cmd2';\n"},
    {"src/held.ts", "import { Item } from './cmd';\nimport { Deps } from './cmd2';\n"
                    "export const held = await import('./cmd');\n"
                    "export function each(run: (item: Item) => void) {}\n"
                    "export function make(): Deps { throw 0; }\n"
                    "export class Hub {\n  start(deps: Deps, then: (item: Item) => void) {}\n}\n"},
    {"src/use.ts", "import { cmd, start } from './all';\nimport { held, each, make, Hub } from "
                   "'./held';\nexport async function run(hub: Hub) {\n  cmd.boot(1);\n"
                   "  start(2);\n  held.boot(3);\n  held.wrapped(4);\n"
                   "  each((item) => item.go());\n  const { load, item } = make();\n"
                   "  load('a').go();\n  item.go();\n"
                   "  hub.start({ load, item }, (each) => each.go());\n"
                   "  for (const kid of item.kids) kid.go();\n"
                   "  (await import('./cmd2')).boot(5);\n}\n"},
    {"src/late.ts", "import { held } from './held';\nexport const go = (d) => {\n"
                    "  held.boot(1);\n  new held.Item().go();\n  d.load();\n};\n"}};

/// Names that their file alone has: a method of an example group, a test by its title, a
/// function of a callback, a program in a string. What another file calls so is another's.
inline const Project kConfined{
    {"app/till.rb", "class Till\n  def total\n    store\n  end\n  def store\n  end\nend\n"},
    {"app/use.rb", "class Use\n  def go(x)\n    x.till\n    x.total\n    store\n    Till.new\n"
                   "    x.saves\n  end\nend\ndef store\nend\n"},
    {"spec/till_spec.rb", "describe 'a till' do\n  let(:till) { Till.new }\n"
                          "  def store\n    till.total\n  end\n  it 'saves' do\n    store\n"
                          "    till.store\n  end\nend\n"},
    {"spec/other_spec.rb", "describe 'another' do\n  it 'saves' do\n    till\n    store\n"
                           "  end\nend\n"},
    {"spec/run_spec.rb", "def stub\n  File.write('a.rb', <<~RUBY)\n    class Till\n"
                         "      def total\n        tax\n      end\n      def tax\n      end\n"
                         "    end\n    Till.new.total\n  RUBY\nend\n"},
    {"web/till.test.ts", "import { total } from './total';\ndescribe('till', () => {\n"
                         "  it('total', () => {\n    total();\n  });\n});\n"},
    {"web/stub.test.ts", "import { total } from './total';\ndescribe('a stub', () => {\n"
                         "  function total() { return 1; }\n"
                         "  class Till { saves() { total(); } }\n"
                         "  it('stubs', () => {\n    total();\n    new Till().saves();\n  });\n"
                         "});\ndescribe('another', () => {\n  it('has', () => {\n    total();\n"
                         "  });\n});\n"},
    {"web/total.ts", "export function total() {\n  return db.saves();\n}\n"
                     "export const till = { total };\n"}};

/// Two languages in one package: a use in the one hangs on the other's accessor, on the name its
/// file's class is given, and on there being a file of the other at all.
inline const Project kSharedPackages{
    {"p/Jay.java",
     "package p;\npublic class Jay extends Kay {\n  private String name;\n"
     "  public String getName() { return name; }\n  public void setName(String n) { }\n"
     "  @Override public int getSize() { return 2; }\n"
     "  int f(Kay k) { return k.getSize() + UtilKt.top() + Tools.far(); }\n"
     "  void g() { any().getSize(); Kay.Companion.make().run(1); }\n}\n"},
    {"q/Use.java", "package q;\nimport p.*;\nimport static p.UtilKt.top;\n"
                   "class Use { int h(Jay j) { return top() + j.getSize(); } }\n"},
    {"p/Kay.kt",
     "package p\nopen class Kay {\n  open val size: Int = 1\n"
     "  open fun run(n: Int) {}\n  companion object { fun make(): Kay { return Kay() } }\n"
     "}\n"},
    {"p/util.kt",
     "package p\nfun top(): Int { return 1 }\nfun f(j: Jay): String { return j.name }\n"},
    {"p/more.kt", "@file:JvmName(\"Tools\")\npackage p\nfun far(): Int { return 1 }\n"
                  "class Low : Jay() { override fun run(n: Int) { name = getName() } }\n"}};

/// Code that a file shows and does not run, in fences and in a string, and a method that a block
/// gives an object nobody names. What each says of a whole file (a package, a `global using`, an
/// include, a `#[path]`, an extension) is of no file here: only of the ones that say it themselves.
inline const Project kShown{
    {"README.md",
     "# Till\n\n```go\npackage till\n\nfunc Total() int { return 1 }\n```\n\n"
     "```kotlin\npackage p\n\nfun Till.total(): Int { return 1 }\n```\n\n"
     "```csharp\nglobal using Shop;\n\nstatic class More { static int Sum(this Till t) => 1; }\n"
     "```\n\n```c\n#include <till.h>\n#define SUM(x) x\nint sum(void) { return SUM(1); }\n"
     "```\n\n```rust\n#[path = \"other.rs\"]\nmod parts;\n```\n\n"
     "```php\n<?php\nfunction Total() {}\n```\n"},
    {"docs/java.md", "```java\npackage p;\nclass Till { int total() { return 1; } }\n```\n"},
    {"p/Till.kt", "package p\nclass Till {}\nfun Till.total(): Int { return 2 }\n"},
    {"q/Use.java",
     "package q;\nimport p.*;\nclass Use { int go(Till t) { return TillKt.total(t); } }\n"},
    {"q/Use.kt", "package q\nimport p.*\nfun go(t: Till): Int { return t.total() }\n"},
    {"cs/Till.cs", "namespace Shop;\npublic class Till { }\n"},
    {"cs/Use.cs", "namespace Web;\nclass Use { int Go(Till t) => t.Sum(); }\n"},
    {"till/till.go", "package till\n\nfunc go_() int { return Total() }\n"},
    {"src/till.c", "#include \"till.h\"\nint go(void) { return sum(); }\n"},
    {"src/till.h", "int sum(void);\n"},
    {"src/main.rs", "mod parts;\nfn main() { parts::go(); }\n"},
    {"src/parts.rs", "pub fn go() {}\n"},
    {"web/till.php", "<?php\nfunction go() { return total(); }\n"},
    {"app/till.rb", "class Till\n  def total\n    1\n  end\nend\n"},
    {"spec/till_spec.rb",
     "def stub\n  Class.new(Till) do\n    def total\n      2\n    end\n  end\nend\n"
     "Till.class_eval do\n  def more\n    total\n  end\nend\n"
     "File.write('a.c', <<~C)\n  #include <till.h>\n  int sum(void) { return 1; }\nC\n"},
    {"app/use.rb", "def go(till)\n  till.more\n  till.total\n  Till.new.more\nend\n"}};

/// Types named by a path, and two called the same: which a value has is told by the class that
/// writes the name, by what it is built on and by the definition's row (types/places.hpp).
inline const Project kTypePlaces{
    {"p/Kit.java", "package p;\nclass Kit { int size() { return 1; } }\n"},
    {"p/Base.java", "package p;\nclass Base {\n  static class Kit { int size() { return 2; } }\n"
                    "  static class Box { int size() { return 3; } }\n}\n"},
    {"p/Spec.java", "package p;\nclass Helper {\n  Kit kit;\n"
                    "  int run(Spec s) { return s.make().size(); }\n}\n"
                    "class Spec extends Base {\n  Kit made;\n  Box box;\n"
                    "  Kit make() { return made; }\n}\n"},
    {"p/Use.java", "package p;\nclass Use {\n  Base.Box box;\n"
                   "  int run(Spec s) { return s.made.size() + s.box.size() + box.size(); }\n"
                   "  int go(p.Base.Kit k) { return k.size(); }\n}\n"},
    {"q/Outer.kt", "package q\nopen class Outer {\n  class Inner { fun size(): Int { return 1 } }\n"
                   "}\nclass Inner { fun size(): Int { return 2 } }\n"},
    {"q/Use.kt", "package q\nclass Low : Outer() {\n  val inner: Inner? = null\n}\n"
                 "class Use {\n  fun run(l: Low, i: Outer.Inner): Int { return i.size() }\n"
                 "  fun go(l: Low): Int? { return l.inner?.size() }\n}\n"},
    {"r/Base.cs", "namespace R { public class Base { public class Kit { public int Size() "
                  "{ return 1; } } } }\n"},
    {"r/Kit.cs", "namespace R { public class Kit { public int Size() { return 2; } } }\n"},
    {"r/Spec.cs", "namespace R {\n  class Spec : Base { public Kit Make() { return null; } }\n"
                  "  class Use { int Run(Spec s) { return s.Make().Size(); } }\n}\n"},
    {"Out.swift", "class Out { class Kit { func size() -> Int { return 1 } } }\n"
                  "extension Out {\n  func run(k: Kit) -> Int { return k.size() }\n}\n"},
    {"More.swift", "class Kit { func size() -> Int { return 2 } }\n"
                   "extension Out {\n  func go(k: Kit) -> Int { return k.size() }\n}\n"
                   "func use(o: Out, k: Out.Kit) -> Int { return k.size() }\n"}};

/// Tables that `require` hands on: a module that is another one, one that adds to it, a third file
/// that adds to the table of a module, and other tables of the same name.
inline const Project kLuaModules{
    {"glob.lua", "Glob = {}\nfunction Glob.open() end\nreturn Glob\n"},
    {"globmore.lua", "function Glob.shut() end\n"},
    {"hand.lua", "return require('pkg.real')\n"},
    {"kit.lua", "local Kit = {}\nfunction Kit.open() end\nreturn Kit\n"},
    {"main.lua", "local Kit = require('kit')\nlocal Real = require('hand')\n"
                 "local more = require('more')\nlocal Glob = require('glob')\n"
                 "local function run()\n  Kit.open()\n  Kit.shut()\n  Real.shut()\n"
                 "  more.open()\n  more.shut()\n  Glob.shut()\nend\n"},
    {"more.lua", "local Kit = require('kit')\nfunction Kit.shut() end\nreturn Kit\n"},
    {"other.lua", "local Kit = {}\nfunction Kit.shut() end\nreturn Kit\n"},
    {"pkg/real.lua", "local Real = {}\nlocal Kit = {}\nfunction Real.shut() end\n"
                     "function Kit.shut() end\nreturn Real\n"}};

/// What a class gives its objects, and who writes the same on one of theirs, on one of another
/// class, or on one that nobody tells the class of: that write changes no edge, only what a rename
/// asks about (Resolver::trusted_refs).
inline const Project kStrangers{
    {"s/kit.py", "class Till:\n    def open(self): ...\n    def shut(self): ...\n"
                 "class Fake:\n    def open(self): ...\n"},
    {"s/keep.py", "from s.kit import Till\nclass Keep:\n    kind = Till\n    def __init__(self):\n"
                  "        self.till = Till()\n        self.spare = self.kind()\n"
                  "    def go(self):\n        self.till.open()\n        self.spare.shut()\n"},
    {"s/tall.py", "from s.keep import Keep\nclass Tall(Keep):\n    def went(self):\n"
                  "        self.till.open()\n        self.till.shut()\n"
                  "def run(keep: Keep):\n    keep.till.open()\n    keep.spare.open()\n"},
    {"s/put.py", "def put(keep, x):\n    keep.till = x\n    keep.spare = x\n"},
    {"s/give.py", "from s.keep import Keep\nfrom s.kit import Fake\ndef give(keep: Keep, box):\n"
                  "    box.till = keep\n    box.till.open()\n    keep.spare = Fake()\n"}};

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_JOINED_PROJECTS_HPP
