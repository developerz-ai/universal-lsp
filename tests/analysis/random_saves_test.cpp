// Invalidation, checked whole: random edits to every language's resolve
// fixture, and the updated graph compared with a fresh one after each. The
// same seeds give the same edits, so a failure here repeats; the message names
// the edit and the first answers that differ. Each run is made twice, on a graph extracted
// and settled in place, and on one restored from what a cache kept (restored.hpp): the
// state every daemon and every CLI init begins in. Before a release each test takes many more
// seeds, and any one is run again by its number (random_seeds.hpp).
#include "joined_projects.hpp"
#include "random_saves.hpp"
#include "random_seeds.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace fs = std::filesystem;

/// The parameter `start` of a run, a word of its name.
test::Start start_of(const std::string& word) {
    return word == "restored" ? test::Start::restored : test::Start::extracted;
}

using NameSeedStart = std::tuple<std::string, std::uint32_t, std::string>;
using SeedStart = std::tuple<std::uint32_t, std::string>;

class RandomSaves : public testing::TestWithParam<NameSeedStart> {};

TEST_P(RandomSaves, LeaveWhatAFreshGraphSays) {
    const auto& [language, own, start] = GetParam();
    const auto project = test::read_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / language / "resolve");
    for (const auto seed : test::seeds_of_run({own}, {.number = own - 1U, .all = 4U}, 60U)) {
        test::RandomSaves saves(project, seed, start_of(start));
        ASSERT_TRUE(saves.any()) << language << " has no source file";
        int resolved_nothing = 0;
        std::string wrong;
        for (int edit = 0; edit < 60 && wrong.empty(); ++edit) {
            wrong = saves.step();
            EXPECT_EQ(wrong, "") << "seed " << seed << ", edit " << edit;
            resolved_nothing += saves.only_shifted() && saves.files_resolved() == 0 ? 1 : 0;
        }
        // A shifted file resolves nothing, or the test no longer covers that path.
        // An edit that changed no text, or an import, does not show it.
        EXPECT_TRUE(resolved_nothing > 0 || !wrong.empty()) << "seed " << seed;
    }
}

// A `.h` goes from C to C++ and back as its text does, its names and the
// edges to them with it, whoever includes it. One ctest entry per seed: all
// twelve in one were 8 s of CPU, at the per-test budget under load.
const test::Project kHeaders{
    {"include/shape.h", "struct shape { int sides; };\nint area(struct shape *s);\n"
                        "int scale(int n);\n"},
    {"include/box.h", "#include \"shape.h\"\nnamespace box {\nclass Box {\npublic:\n"
                      "  int area() const;\n  int grow(int by) { return scale(by); }\n};\n}\n"},
    {"src/shape.c", "#include \"../include/shape.h\"\nint scale(int n) { return n; }\n"
                    "int area(struct shape *s) { return scale(s->sides); }\n"},
    {"src/box.cpp", "#include \"../include/box.h\"\nnamespace box {\n"
                    "int Box::area() const { return scale(2); }\n}\n"
                    "int use() { box::Box b; return b.grow(1) + b.area(); }\n"}};

class RandomSavesOfHeaders : public testing::TestWithParam<SeedStart> {};

TEST_P(RandomSavesOfHeaders, ChangeLanguageAndLeaveWhatAFreshGraphSays) {
    const auto& [seed, start] = GetParam();
    test::RandomSaves saves(kHeaders, seed, start_of(start));
    for (int edit = 0; edit < 60; ++edit) {
        ASSERT_EQ(saves.step(), "") << "seed " << seed << ", edit " << edit;
    }
}

std::string seed_and_start(const testing::TestParamInfo<SeedStart>& run) {
    return "seed" + std::to_string(std::get<0>(run.param)) + "_" + std::get<1>(run.param);
}

INSTANTIATE_TEST_SUITE_P(Seeds, RandomSavesOfHeaders,
                         testing::Combine(testing::Values(1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U,
                                                          11U, 12U),
                                          testing::Values("extracted", "restored")),
                         seed_and_start);

// What a macro is where it is used is decided by the lines around it, in any header: an
// `#undef` that moves into an `#if` or over an `#include`, one that makes another name of
// what it is given, and an include nobody can read. A tag and a typedef are two names.
const test::Project kMacros{
    {"limit.h", "#define LIMIT 1\n#undef LIMIT\n#if WIDE\n#define LIMIT 2\n#endif\n"
                "#include \"take.h\"\n#undef TAKE\n#define TAKE(o, f) SAME((o)->f)\n"},
    {"take.h", "#define SAME(x) (x)\n#define TAKE(o, f) f\n#include CONFIG_H\n#define NAME(x) #x\n"
               "#define HAND(x) SAME(x)\n#define BOTH(x) NAME(x)\n"},
    {"color.h", "enum color { RED };\ntypedef enum { BLUE } shade;\nstruct vt { int n; };\n"
                "typedef struct vt vt;\ntypedef struct { int n; } box;\nint n;\n"},
    {"main.c", "#include \"limit.h\"\n#include \"color.h\"\n"
               "int run(vt *v, struct vt *w, box *b) {\n  enum color c = RED;\n  shade s = BLUE;\n"
               "  if (LIMIT) { enum { RED }; c = RED; }\n  NAME(n); HAND(n); BOTH(n);\n"
               "  return v->n + w->n + b->n + TAKE(v, n) + LIMIT;\n}\n"}};

class RandomSavesOfMacros : public testing::TestWithParam<SeedStart> {};

TEST_P(RandomSavesOfMacros, LeaveWhatAFreshGraphSays) {
    const auto& [seed, start] = GetParam();
    test::RandomSaves saves(kMacros, seed, start_of(start));
    for (int edit = 0; edit < 60; ++edit) {
        ASSERT_EQ(saves.step(), "") << "seed " << seed << ", edit " << edit;
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, RandomSavesOfMacros,
                         testing::Combine(testing::Values(1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U,
                                                          11U, 12U),
                                          testing::Values("extracted", "restored")),
                         seed_and_start);

// Imports of one block, one inline module and one class, names that get another one
// on the way, globs both ways: what a file depends on reaches through all of them.
const test::Project kScopedRust{
    {"src/lib.rs", "pub mod a;\npub mod b;\nmod face;\nuse crate::face::{run, Thing};\n"
                   "fn one() { use crate::b::f; f(); run(); }\nfn two() { f(); Thing::new(); }\n"
                   "mod tests {\n    use super::*;\n    fn t() { two(); run(); a::f(); }\n}\n"},
    {"src/a.rs", "pub fn f() {}\npub fn g() {}\npub mod inner {\n    pub fn f() {}\n}\n"
                 "pub use crate::b::*;\n"},
    {"src/b.rs", "pub fn f() {}\npub struct Thing;\nimpl Thing { pub fn new() {} }\n"
                 "pub use crate::a::g as h;\npub use crate::a::*;\n"},
    {"src/face.rs", "pub use crate::a::{f as run, inner::f};\npub use crate::b::{Thing, h};\n"
                    "use args::f as other;\nmod args;\nfn go() { other(); h(); }\n"},
    {"src/face/args.rs", "use super::h;\npub fn f() { h(); super::go(); }\n"}};
// Two crates, a module whose file a `#[path]` names, `impl`s in another file, and macros
// of which one declares something into the block that calls it.
const test::Project kRustCrates{
    {"Cargo.toml", "[workspace]\nmembers = [\"core\", \"app\"]\n"},
    {"core/Cargo.toml", "[package]\nname = \"my-core\"\nedition = \"2021\"\n"},
    {"app/Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"
                       "[dependencies]\nmy-core = { path = \"../core\" }\n"},
    {"core/src/lib.rs",
     "mod kind;\npub mod seq;\npub use kind::kind;\npub use seq::*;\n"
     "pub use kind::Kind;\n#[macro_export]\nmacro_rules! show { () => { 1 } }\n"
     "macro_rules! def { () => { fn made() {} } }\nfn run() { show!(); step(); }\n"
     "fn all() { def!(); step(); }\n"},
    {"core/src/kind.rs", "pub enum Kind { Bare, Tuple(u8) }\npub const MAX: u8 = 1;\n"
                         "pub fn kind() -> Kind { Kind::Tuple(MAX) }\n"
                         "impl Kind { pub const ALL: u8 = MAX; }\n"},
    {"core/src/seq.rs", "use crate::kind::{Kind, MAX};\npub struct Seq { pub at: u8 }\n"
                        "impl Kind { pub fn next(&self) -> u8 { Self::ALL + MAX } }\n"
                        "pub fn step() -> Seq { Seq { at: MAX } }\n"
                        "#[path = \"seq_tests.rs\"]\nmod tests;\n"},
    {"core/src/seq_tests.rs", "use super::*;\nfn t() { let s = step(); s.at; Kind::next(&k); }\n"},
    {"app/src/lib.rs", "use my_core::{step, Kind};\nuse my_core::kind as make;\npub fn go() {\n"
                       "    step(); make(); f(Kind::Bare);\n    my_core::seq::step();\n}\n"},
    {"app/tests/it.rs", "use app::go;\nuse my_core::*;\nfn it() { go(); step(); show!(); }\n"}};
// Items that a macro is given: a macro in the file, in another one and by a `use`, that hands
// them on, that hides them behind an `#[cfg]`, that drops them, and one nobody has.
const test::Project kGivenRust{
    {"src/lib.rs", "#[macro_use]\nmod rules;\nmod net;\nuse net::{dial, Socket};\n"
                   "macro_rules! near { ($($t:tt)*) => { $($t)* } }\n"
                   "near! {\n    mod user;\n    fn close() { dial(); }\n}\n"
                   "fn run(s: &Socket) { s.send(); close(); dial(); user::go(); }\n"},
    {"src/rules.rs", "macro_rules! on { ($($i:item)*) => { $($i)* } }\n"
                     "macro_rules! when { ($($i:item)*) => { $( #[cfg(unix)] $i )* } }\n"
                     "macro_rules! off { ($($i:item)*) => {} }\npub(crate) use on as given;\n"},
    {"src/net.rs", "use crate::rules::given;\non! {\n    pub struct Socket { pub fd: u8 }\n"
                   "    pub fn dial() { helper(); }\n}\n"
                   "when! {\n    impl Socket { pub fn send(&self) { helper(); } }\n}\n"
                   "given! {\n    fn helper() {}\n    other! { fn more() { helper(); } }\n}\n"
                   "off! { fn helper() {} }\n"},
    {"src/user.rs", "use crate::net::*;\npub fn go() { dial(); let s = Socket { fd: 1 }; "
                    "s.send(); s.fd; crate::close(); }\n"}};
const test::Project kScopedPython{
    {"a.py", "def f(): ...\nclass T:\n    def go(self): ...\n"},
    {"b.py", "from a import f as g\nfrom a import T\ndef f(): ...\ndef make() -> T: ...\n"},
    {"u.py", "from a import f\ndef one():\n    from b import f, g\n    f()\n    g()\n"
             "def two():\n    from b import make\n    make().go()\n    f()\n"
             "class C:\n    from b import f\n    def m(self):\n        f()\n"}};

// Whose attribute `self.side` is depends on what the base in another file has, as what a keyword
// names does on its `__init__`; an alias is used where only a type is written.
const test::Project kPythonUses{
    {"p/base.py", "import lib\nclass Box(lib.Base):\n    tint = 0\n    def __init__(self, side):\n"
                  "        self.side = side\n        self.low, self.high = side\n"
                  "    def edge(self): ...\n"},
    {"p/kinds.py", "from lib import make\nSize = make()\nBase = make()\nclass Kind: ...\n"},
    {"p/cube.py",
     "from p.base import Box\nfrom p.kinds import Size, Base\nclass Cube(Box):\n"
     "    def __init__(self):\n        self.side = 1\n        self.edge = 2\n"
     "        self.tint = 3\n        self.deep = 4\n"
     "    def show(self, by: Size):\n"
     "        return self.side, self.edge, self.tint, self.deep\nclass Row(Base): ...\n"},
    {"p/use.py",
     "from p.cube import Cube\nfrom p.base import Box\nimport p.kinds as kinds\n"
     "def run(c: Cube, x, k: kinds.Size, t: 'Box'):\n    Box(side=1)\n    Cube(side=2)\n"
     "    return c.side, c.deep, c.edge, Cube.tint, x.low\n"}};
// What a factory makes, and by it what each test calls, is said in a file of its own.
const test::Project kFactories{
    {"app/till.rb", "class Till\n  def close\n  end\nend\n"},
    {"app/door.rb", "class Door\n  def close\n  end\nend\n"},
    {"spec/factories.rb", "FactoryBot.define do\n  factory :till, aliases: [:box] do\n"
                          "    door\n    factory :late_till\n  end\n"
                          "  factory :door, class: 'Door'\nend\n"},
    {"spec/more.rb", "Fabricator(:shelf, from: 'Door')\nFabricator(:rack, from: :shelf)\n"
                     "Fabricator(:kid, from: :late_till)\n"},
    {"spec/a_spec.rb", "describe Till do\n  let(:t) { create(:till) }\n"
                       "  let(:many) { create_list(:door, 2) }\n  it(\"goes\") { t.close }\n"
                       "  it(\"ends\") do\n    d = build(:door)\n    d.close\n"
                       "    Fabricate(:rack).close\n  end\nend\n"},
    {"spec/b_spec.rb", "describe Door do\n  let(:kid) { create(:kid) }\n"
                       "  it(\"shuts\") { kid.close }\n  it(\"is\") { build(:box).close }\n"
                       "end\n"}};
const test::Project kScopedPhp{
    {"composer.json", "{\"autoload\": {\"psr-4\": {\"App\\\\\": \"src/\"}}}"},
    {"lib/text.php", "<?php\nnamespace App;\nfunction format() {}\nfunction area() {}\n"},
    {"src/Shape.php", "<?php\nnamespace App;\nclass Shape { public function go() {} }\n"
                      "function area(): Shape { return new Shape(); }\n"},
    {"index.php", "<?php\nnamespace Web;\nuse function App\\format as fmt;\n"
                  "use function App\\{area, gone as away};\nuse App\\Shape;\n"
                  "function go() { fmt(); area()->go(); away(); }\nfunction fmt2() { go(); }\n"}};

// Routes and what serves them, each way an edge out of one is made: a name, a
// closure, a decorated function, an action named by convention, and prefixes
// from elsewhere in the file.
const test::Project kRoutes{
    {"config/routes.rb", "Rails.application.routes.draw do\n  get 'about', to: 'pages#about'\n"
                         "  namespace :api do\n    resources :users, only: [:show]\n  end\nend\n"},
    {"app/pages_controller.rb", "class PagesController\n  def about\n    load_page\n  end\n"
                                "  def load_page\n  end\nend\n"},
    {"app/api/users_controller.rb",
     "module Api\n  class UsersController\n    def show\n    end\n  end\nend\n"},
    {"web/api.py", "from web.store import load\nrouter = APIRouter(prefix='/shop')\n\n\n"
                   "@router.get('/{id}')\ndef show(id):\n    return load(id)\n\n\n"
                   "def other():\n    pass\n"},
    {"web/store.py", "def load(id):\n    return id\n"},
    {"src/app.ts", "import { show } from './users';\nimport { auth } from './auth';\n"
                   "const router = express.Router();\nrouter.get('/:id', auth, show);\n"
                   "app.use('/users', router);\napp.post('/in', () => { show(); });\n"},
    {"src/users.ts", "export function show() {}\nexport function list() {}\n"},
    {"src/auth.ts", "export function auth() {}\n"}};

// What a method overrides is the business of its base's file, and of all between: classes
// that come between, overloads, a Go interface that asks for more, a mixin that puts another
// class behind a `super()`.
const test::Project kOverrides{
    {"go.mod", "module m\n"},
    {"p/port.go", "package p\n\ntype Port interface {\n\tStep(n int) error\n\tStop()\n}\n\n"
                  "type Wide interface {\n\tPort\n\tName() string\n}\n"},
    {"p/fake.go", "package p\n\ntype Fake struct{}\n\nfunc (f *Fake) Step(n int) error {\n"
                  "\treturn nil\n}\n\nfunc (f *Fake) Stop() {}\n"},
    {"p/more.go", "package p\n\nfunc (f *Fake) Name() string {\n\tf.Stop()\n\treturn \"\"\n}\n"},
    {"q/Port.java", "package q;\ninterface Port { void step(int n); void step(Item i); }\n"},
    {"q/Item.java", "package q;\nclass Item {}\n"},
    {"q/Base.java", "package q;\nclass Base implements Port {\n  public void step(int n) {}\n"
                    "  public void step(Item i) {}\n  void own() { step(1); }\n}\n"},
    {"q/Fake.java",
     "package q;\nclass Fake extends Base {\n  @Override public void step(int n) {}\n"
     "  void own() { super.own(); }\n}\n"},
    {"r/port.py", "class Port:\n    def step(self): ...\n    def stop(self): ...\n"},
    {"r/fake.py", "from r.port import Port\nclass Fake(Port):\n    def step(self):\n"
                  "        super().step()\n        super().stop()\n"},
    {"r/both.py", "from r.port import Port\nfrom r.fake import Fake as F\nclass Side(Port):\n"
                  "    def step(self): ...\nclass Both(F, Side):\n    pass\n"},
    {"r/port.rb", "class Port\n  def step; end\n  def self.make; end\nend\nmodule Loud\n"
                  "  def step; end\nend\n"},
    {"r/fake.rb", "class Fake < Port\n  include Loud if ENV['x']\n  def step; super; end\n"
                  "  def self.make; new.step; end\nend\n"},
    {"r/more.rb", "class Fake\n  include Loud\n  def step; end\nend\nPort.prepend(Loud)\n"},
    {"s/port.hpp",
     "struct Port {\n  virtual void step(int n);\n  virtual void stop() const;\n};\n"},
    {"s/fake.cpp", "#include \"port.hpp\"\nstruct Fake : Port {\n  void step(int n) override;\n"
                   "  void stop() const;\n};\nvoid Fake::step(int n) { stop(); }\n"},
    {"t/IPort.cs", "interface IPort { void Step(); }\npartial class Fake : IPort { }\n"},
    {"t/Fake.cs", "partial class Fake { public void Step() { Stop(); } void Stop() {} }\n"},
    {"src/lib.rs",
     "pub mod port;\nuse port::Port;\npub struct Fake;\n"
     "impl Fake { pub fn stop(&self) {} }\n"
     "impl Port for Fake {\n    fn step(&self) { self.stop(); }\n    fn stop(&self) {}\n}\n"},
    {"src/port.rs", "pub trait Port {\n    fn step(&self);\n    fn stop(&self);\n}\n"}};

/// Two files that define the same names, and one whose import says which it means and names
/// nothing that it brings: what another file reads through that one changes with the import.
const test::Project kOpenImports{
    {"Low.cs", "using M;\nclass Low : Mid {\n    void Go() { Hit(); B.Hit(); }\n    public "
               "override void Step() {}\n}\n"},
    {"Mid.cs", "using X;\nnamespace M {\npublic class Mid : Base {\n    public Base B;\n}\n}\n"},
    {"Use.cs", "using Y;\nclass Use {\n    void Go(Base b) { b.Hit(); }\n}\n"},
    {"X.cs", "namespace X {\npublic class Base {\n    public void Hit() {}\n    public virtual "
             "void Step() {}\n}\n}\n"},
    {"Y.cs", "namespace Y {\npublic class Base {\n    public void Hit() {}\n    public virtual "
             "void Step() {}\n}\n}\n"},
    {"go.mod", "module m\n"},
    {"l/Low.kt", "package l\n\nimport m.Mid\n\nclass Low : Mid() {\n    fun go() { hit() }\n    "
                 "override fun step() {}\n}\n"},
    {"low.cpp", "void Mid::go() { hit(); }\n"},
    {"low.rb", "require_relative 'mid'\nclass Low < Mid\n  def go; hit; end\nend\n"},
    {"low/low.go", "package low\n\nimport \"m/mid\"\n\nfunc Go(m mid.Mid) { m.Make().Hit() }\n"},
    {"m/Mid.kt", "package m\n\nimport x.*\n\nopen class Mid : Base()\n"},
    {"mid.cpp", "#include \"x.hpp\"\nstruct Mid : Base {\n  void go();\n};\n"},
    {"mid.rb", "require_relative 'x'\nclass Mid < Base\nend\n"},
    {"mid/mid.go", "package mid\n\nimport \"m/x/store\"\n\ntype Mid struct{}\n\nfunc (m Mid) "
                   "Make() store.Item { return store.Item{} }\n"},
    {"u/Use.kt", "package u\n\nimport y.*\n\nfun use(b: Base) { b.hit() }\n"},
    {"use.cpp", "#include \"y.hpp\"\nvoid use(Base b) { b.hit(); }\n"},
    {"use.rb", "require_relative 'y'\nBase.new.hit\n"},
    {"use/use.go", "package use\n\nimport \"m/y/store\"\n\nfunc Use(i store.Item) { i.Hit() }\n"},
    {"x.hpp", "struct Base {\n  void hit();\n};\n"},
    {"x.rb", "class Base\n  def hit; end\nend\n"},
    {"x/Base.kt", "package x\n\nopen class Base {\n    fun hit() {}\n    open fun step() {}\n}\n"},
    {"x/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
    {"y.hpp", "struct Base {\n  void hit();\n};\n"},
    {"y.rb", "class Base\n  def hit; end\nend\n"},
    {"y/Base.kt", "package y\n\nopen class Base {\n    fun hit() {}\n    open fun step() {}\n}\n"},
    {"y/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"}};

/// Names that no import of a file gives: of a module two files declare, of a script, of a
/// namespace that has two, and an accessor's.
const test::Project kAmbientModules{
    {"types/serve.d.ts", "declare module \"bun\" {\n  import { Till } from \"till\";\n"
                         "  function serve(o: ServeOptions): Server;\n"
                         "  interface Server { stop(): void }\n"
                         "  namespace Spawn { interface Readable { fd: number } }\n"
                         "  export import SpawnOptions = Spawn;\n"
                         "  function spawn(o: SpawnOptions.Readable): Till;\n}\n"},
    {"types/more.d.ts", "declare module \"bun\" {\n  interface ServeOptions { port: number }\n"
                        "  function stopAll(s: Server): void;\n}\n"
                        "declare module \"till\" {\n  interface Till { stop(): void }\n}\n"},
    {"types/globals.d.ts", "declare var Bun: typeof import(\"bun\");\n"
                           "interface Done { at: number }\n"},
    {"src/use.ts", "import { serve, type Server, Spawn as S } from \"bun\";\n"
                   "import * as all from \"bun\";\n"
                   "export function run(s: Server, d: Done) {\n  serve({ port: d.at });\n"
                   "  s.stop();\n  all.serve();\n}\nexport function io(r: S.Readable) {}\n"},
    {"src/box.ts", "export interface Item { flag: boolean }\nexport class Box implements Item {\n"
                   "  get flag() { return true; }\n  set flag(v: boolean) {}\n}\n"},
    {"src/open.ts", "import { Box } from './box';\nexport function open() {\n"
                    "  const b = new Box();\n  b.flag = true;\n  return b.flag;\n}\n"}};

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (fs::is_directory(entry.path() / "resolve")) {
            out.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(out);
    return out;
}

std::string name_seed_start(const testing::TestParamInfo<NameSeedStart>& run) {
    return std::get<0>(run.param) + "_seed" + std::to_string(std::get<1>(run.param)) + "_" +
           std::get<2>(run.param);
}

INSTANTIATE_TEST_SUITE_P(Languages, RandomSaves,
                         testing::Combine(testing::ValuesIn(languages()),
                                          testing::Values(1U, 2U, 3U, 4U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

const std::map<std::string, const test::Project*> kProjects{
    {"a_crate_of_scopes", &kScopedRust},
    {"ambient_modules", &kAmbientModules},
    {"autoloads", &test::kAutoloads},
    {"confined", &test::kConfined},
    {"crates", &kRustCrates},
    {"factories", &kFactories},
    {"given_items", &kGivenRust},
    {"frameworks", &test::kFrameworks},
    {"headers", &kHeaders},
    {"lua_modules", &test::kLuaModules},
    {"macros", &kMacros},
    {"modules", &test::kModules},
    {"open_imports", &kOpenImports},
    {"overrides", &kOverrides},
    {"php_scopes", &kScopedPhp},
    {"python_scopes", &kScopedPython},
    {"python_uses", &kPythonUses},
    {"routes", &kRoutes},
    {"shared_packages", &test::kSharedPackages},
    {"shown", &test::kShown},
    {"strangers", &test::kStrangers},
    {"type_places", &test::kTypePlaces}};

/// Two seeds a test, the one named and the next: each save builds a fresh graph to compare,
/// which keeps a test under the per-test budget. Six tests a project, which share the wide ranges.
class RandomSavesOfProjects : public testing::TestWithParam<NameSeedStart> {};

TEST_P(RandomSavesOfProjects, LeaveWhatAFreshGraphSays) {
    const auto& [name, first, start] = GetParam();
    const test::Share share{.number = first / 2U, .all = 6U};
    for (const auto seed : test::seeds_of_run({first, first + 1U}, share, 300U)) {
        test::RandomSaves saves(*kProjects.at(name), seed, start_of(start));
        std::string wrong;
        for (int edit = 0; edit < 60 && wrong.empty(); ++edit) {
            wrong = saves.step();
            EXPECT_EQ(wrong, "") << "seed " << seed << ", edit " << edit;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Scopes, RandomSavesOfProjects,
                         testing::Combine(testing::Values("a_crate_of_scopes", "php_scopes",
                                                          "python_scopes", "python_uses",
                                                          "strangers"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

INSTANTIATE_TEST_SUITE_P(Crates, RandomSavesOfProjects,
                         testing::Combine(testing::Values("crates"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

INSTANTIATE_TEST_SUITE_P(GivenItems, RandomSavesOfProjects,
                         testing::Combine(testing::Values("given_items"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

INSTANTIATE_TEST_SUITE_P(Overrides, RandomSavesOfProjects,
                         testing::Combine(testing::Values("overrides"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

INSTANTIATE_TEST_SUITE_P(OpenImports, RandomSavesOfProjects,
                         testing::Combine(testing::Values("open_imports"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

// What joins files that do not name each other: an autoloader, a test framework, a package, a
// module between them; and what looks as if it did.
INSTANTIATE_TEST_SUITE_P(
    Joined, RandomSavesOfProjects,
    testing::Combine(testing::Values("ambient_modules", "autoloads", "confined", "factories",
                                     "frameworks", "lua_modules", "modules", "shared_packages",
                                     "shown", "type_places"),
                     testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                     testing::Values("extracted", "restored")),
    name_seed_start);

INSTANTIATE_TEST_SUITE_P(Routes, RandomSavesOfProjects,
                         testing::Combine(testing::Values("routes"),
                                          testing::Values(1U, 3U, 5U, 7U, 9U, 11U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

// A branch switched is many files at once, edited, new and gone: what one means to another
// is asked while neither is resolved again.
class RandomBatches : public testing::TestWithParam<NameSeedStart> {};

TEST_P(RandomBatches, LeaveWhatAFreshGraphSays) {
    const auto& [name, own, start] = GetParam();
    const auto known = kProjects.find(name);
    const auto project = known != kProjects.end()
                             ? *known->second
                             : test::read_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / name / "resolve");
    for (const auto seed : test::seeds_of_run({own}, {.number = own - 1U, .all = 3U}, 60U)) {
        test::RandomSaves saves(project, seed, start_of(start));
        std::string wrong;
        for (int batch = 0; batch < 12 && wrong.empty(); ++batch) {
            wrong = saves.step(15);
            EXPECT_EQ(wrong, "") << "seed " << seed << ", batch " << batch;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, RandomBatches,
                         testing::Combine(testing::ValuesIn(languages()),
                                          testing::Values(1U, 2U, 3U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

// By their names, which scripts/lib/test-targets.ts reads: those of kProjects.
INSTANTIATE_TEST_SUITE_P(
    Projects, RandomBatches,
    testing::Combine(testing::Values("a_crate_of_scopes", "ambient_modules", "autoloads",
                                     "confined", "crates", "factories", "frameworks", "given_items",
                                     "headers", "lua_modules", "macros", "modules", "overrides",
                                     "php_scopes", "python_scopes", "python_uses", "routes",
                                     "shared_packages", "shown", "strangers", "type_places"),
                     testing::Values(1U, 2U, 3U), testing::Values("extracted", "restored")),
    name_seed_start);

// Each failed before an entry held what is around a definition.
INSTANTIATE_TEST_SUITE_P(OnceStale, RandomSaves,
                         testing::Combine(testing::Values("swift"), testing::Values(15U, 20U),
                                          testing::Values("extracted", "restored")),
                         name_seed_start);

TEST(SaveEquivalence, VersionedHeadSeeds) {
    using Saves = test::RandomSaves;
    const test::Project files{{"helper.ts", "export function help() {}\n"},
                              {"provider.ts", "export function pay() {}\n"},
                              {"reader.ts", "import { pay } from './provider';\npay();\n"}};
    const test::SaveReplay pinned{
        {{"provider.ts", 16, "pay", "payz"}, {"helper.ts", 16, "help", "helpz"}},
        {{"provider.ts", 16, "payz", "payzz"}},
        {{"helper.ts", 16, "helpz", "helpzz"}}};
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        Saves run(files, 7U, start, Saves::Version::v2), replay(files, 0U, start);
        for (const int edits : {2, 1, 1}) {
            ASSERT_EQ(run.step(edits), "");
            ASSERT_EQ(replay.replay_save(run.replay().back()), std::optional<std::string>{""});
            EXPECT_EQ(run.edges(), replay.edges());
        }
        EXPECT_EQ(run.replay(), pinned);
        EXPECT_EQ(run.text("reader.ts"), files.at("reader.ts"));
    }
}

TEST(SaveEquivalence, LegacySeed) {
    test::RandomSaves legacy({{"a.ts", "function pay() {}\n"}}, 4U, test::Start::extracted);
    ASSERT_EQ(legacy.step(), "");
    EXPECT_EQ(legacy.text("a.ts"), "// a remark 773\nfunction pay() {}\n");
}
} // namespace
