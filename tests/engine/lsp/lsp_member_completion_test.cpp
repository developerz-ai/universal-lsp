// Completion behind a member operator, half typed as it always is: the members of
// what the receiver is, or nothing. The buffer has the line with `|`, the cursor;
// the disk, so the index, does not have it yet.
#include "lsp_navigation_fixture.hpp"

#include <map>

namespace ulsp::test {
namespace {

struct Case {
    std::string name;
    std::string path;
    std::string language;
    std::string text; // the last `|` is the cursor; its line is not saved
    std::vector<std::string> offered;
    std::string first_detail;                     // of the first one; empty: not asked
    std::map<std::string, std::string> also = {}; // other files: path -> text
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.name;
}

/// `far` of B gives what `me` of A gives, the object: each class in a file of its own.
const std::map<std::string, std::string> kThis{
    {"src/above.ts", "export class A {\n  me() { return this; }\n}\n"},
    {"src/below.ts", "import { A } from \"./above\";\n"
                     "export class B extends A {\n  far() { return this.me(); }\n}\n"
                     "export class C extends B {\n  low() {}\n}\n"}};

const std::vector<Case>& cases() {
    static const std::vector<Case> kCases{
        {"TypeScript",
         "src/m.ts",
         "typescript",
         "import { Repo } from \"./repo\";\n"
         "export function run(repo: Repo) {\n  repo.|\n}\n",
         {"find", "save", "size", "close"},
         "find(id: string): string (Repo)",
         {{"src/repo.ts", "export class Base {\n  close(): void {}\n}\n"
                          "export class Repo extends Base {\n  size = 1;\n  private secret = 2;\n"
                          "  static make(): Repo { return new Repo(); }\n"
                          "  find(id: string): string { return id; }\n  save(): void {}\n}\n"
                          "export function use(r: Repo) { return r.size; }\n"}}},
        {"TypeScriptThisSeesPrivate",
         "src/own.ts",
         "typescript",
         "export class Box {\n  private held = 1;\n  open(): number {\n    this.|\n    return 1;\n"
         "  }\n}\n",
         {"held", "open"},
         ""},
        {"TypeScriptClassHasItsStatics",
         "src/st.ts",
         "typescript",
         "class Pool {\n  static make(): Pool { return new Pool(); }\n  take(): number { return 1; "
         "}\n"
         "}\nexport function run() {\n  Pool.|\n}\n",
         {"make"},
         "static make(): Pool (Pool)"},
        {"TypeScriptUnknownReceiver",
         "src/un.ts",
         "typescript",
         "export function run(thing: any) {\n  thing.|\n}\n",
         {},
         ""},
        {"TypeScriptOptionalChain",
         "src/opt.ts",
         "typescript",
         "class Cell {\n  read(): number { return 1; }\n}\n"
         "export function run(cell: Cell | undefined) {\n  cell?.|\n}\n",
         {"read"},
         ""},
        {"JavaScript",
         "src/m.js",
         "javascript",
         "class Shelf {\n  add(book) { return book; }\n  all() { return []; }\n}\n"
         "export function run() {\n  const shelf = new Shelf();\n  shelf.|\n}\n",
         {"add", "all"},
         ""},
        {"Python",
         "pkg/m.py",
         "python",
         "class Animal:\n    def eat(self):\n        return 1\n\n"
         "class Dog(Animal):\n    def bark(self, loud):\n        return loud\n\n"
         "    def _own(self):\n        return 2\n\n"
         "def run(dog: Dog):\n    dog.|\n",
         {"bark", "eat"},
         "def bark(self, loud): (Dog)"},
        {"PythonAttributeOfTheInstance",
         "pkg/s.py",
         "python",
         "class Repo:\n    def find(self):\n        return 1\n\n"
         "class Service:\n    def __init__(self):\n        self.repo = Repo()\n"
         "        self._cache = Repo()\n\n    def run(self):\n        return 1\n\n"
         "def go(service: Service):\n    service.|\n",
         {"repo", "run", "__init__"},
         ""},
        {"JavaScriptFieldOfTheConstructor",
         "src/f.js",
         "javascript",
         "class Service {\n  constructor() {\n    this.repo = 1;\n  }\n"
         "  run() { return 1; }\n}\n"
         "export function go() {\n  const service = new Service();\n  service.|\n}\n",
         {"repo", "run"},
         "(Service)"},
        {"TypeScriptThisIsTheObject",
         "src/me.ts",
         "typescript",
         "import { C } from \"./below\";\nexport function run(c: C) {\n  c.me().|\n}\n",
         {"low", "far", "me"},
         "",
         kThis},
        {"TypeScriptThisThroughAClassBetween",
         "src/far.ts",
         "typescript",
         "import { C } from \"./below\";\nexport function run(c: C) {\n  c.far().|\n}\n",
         {"low", "far", "me"},
         "",
         kThis},
        // Broken code, for no class extends itself: a type that leads to another, and round.
        {"TypeScriptTypesThatGoRound",
         "src/round.ts",
         "typescript",
         "import { X } from \"./x\";\nexport function run(x: X) {\n  x.a().|\n}\n",
         {},
         "",
         {{"src/x.ts", "import { Y } from \"./y\";\n"
                       "export class X extends Y {\n  a() { return this.b(); }\n}\n"},
          {"src/y.ts", "import { X } from \"./x\";\n"
                       "export class Y extends X {\n  b() { return this.a(); }\n}\n"}}},
        {"TypeScriptEnum",
         "src/en.ts",
         "typescript",
         "enum Color {\n  Red,\n  Green,\n}\nexport function run() {\n  Color.|\n}\n",
         {"Green", "Red"},
         ""},
        {"Go",
         "shop/run.go",
         "go",
         "package shop\n\nfunc Run(store *Store) {\n\tstore.|\n}\n",
         {"Get", "Name", "count"},
         "",
         {{"shop/store.go",
           "package shop\n\ntype Store struct {\n\tName  string\n\tcount int\n}\n\n"
           "func (s *Store) Get(id int) string { return s.Name }\n"}}},
        {"Rust",
         "src/m.rs",
         "rust",
         "pub struct Tank {\n    pub level: u32,\n}\n\n"
         "impl Tank {\n    pub fn drain(&mut self) -> u32 { self.level }\n}\n\n"
         "pub fn run(tank: &Tank) {\n    tank.|\n}\n",
         {"drain", "level"},
         ""},
        {"Java",
         "src/M.java",
         "java",
         "class Vehicle {\n  void start() {}\n}\n"
         "class Car extends Vehicle {\n  private int gears;\n  public int speed;\n  Car() {}\n"
         "  void drive(int far) {}\n}\n"
         "class M {\n  void run(Car car) {\n    car.|\n  }\n}\n",
         {"drive", "speed", "start"},
         "void drive(int far) (Car)"},
        // The type's hint says where the file writes it (`in:0/4:Tower`): no part of its name.
        {"JavaTypeWrittenInAClassWithABase",
         "src/N.java",
         "java",
         "class Crane {\n  void lift() {}\n}\n"
         "class Tower extends Crane {\n  Tower next;\n  void turn() {}\n}\n"
         "class N {\n  void run(Tower tower) {\n    tower.|\n  }\n}\n",
         {"next", "turn", "lift"},
         "Tower next; (Tower)"},
        {"Kotlin",
         "src/M.kt",
         "kotlin",
         "open class Lamp {\n  fun on() {}\n}\nclass Desk : Lamp() {\n  val height = 1\n"
         "  private val legs = 4\n  fun lift(by: Int) {}\n}\n"
         "fun run(desk: Desk) {\n  desk.|\n}\n",
         {"height", "lift", "on"},
         ""},
        {"CSharp",
         "src/M.cs",
         "csharp",
         "class Tool {\n  public void Use() {}\n}\n"
         "class Saw : Tool {\n  public int Teeth;\n  private int wear;\n"
         "  public void Cut(int depth) {}\n}\n"
         "class M {\n  void Run(Saw saw) {\n    saw.|\n  }\n}\n",
         {"Cut", "Teeth", "Use"},
         ""},
        {"Php",
         "src/m.php",
         "php",
         "<?php\nclass Page {\n  public function render(): string { return ''; }\n"
         "  private function wash(): void {}\n  public static function make(): Page { return new "
         "Page(); }\n"
         "}\nfunction run(Page $page) {\n  $page->|\n}\n",
         {"render"},
         ""},
        {"PhpStatic",
         "src/s.php",
         "php",
         "<?php\nclass Page2 {\n  public function render(): string { return ''; }\n"
         "  public static function make(): Page2 { return new Page2(); }\n"
         "}\nfunction run() {\n  Page2::|\n}\n",
         {"make"},
         ""},
        {"PhpSelf", // the class, in a method of its objects too
         "src/t.php",
         "php",
         "<?php\nclass Page3 {\n  const WIDE = 1;\n  public function render(): string { return ''; "
         "}\n"
         "  public static function make(): Page3 { return new Page3(); }\n"
         "  public function show() {\n    self::|\n  }\n}\n",
         {"WIDE", "make"},
         ""},
        {"Ruby",
         "lib/m.rb",
         "ruby",
         "class Song\n  def initialize\n  end\n\n  def play(times)\n    times\n  end\n\n  def "
         "stop\n  end\nend\n\n"
         "def run\n  song = Song.new\n  song.|\nend\n",
         {"play", "stop"},
         ""},
        {"Swift",
         "src/M.swift",
         "swift",
         "class Door {\n  var width = 1\n  func open(by: Int) {}\n}\n"
         "func run(door: Door) {\n  door.|\n}\n",
         {"open", "width"},
         ""},
        {"Cpp",
         "src/m.cpp",
         "cpp",
         "class Pump {\npublic:\n  Pump();\n  void prime(int times);\n  int flow;\nprivate:\n  int "
         "worn;\n};\n"
         "void run(Pump* pump) {\n  pump->|\n}\n",
         {"flow", "prime"},
         ""},
    };
    return kCases;
}

class LspMemberCompletion : public LspNavigation, public testing::WithParamInterface<Case> {
protected:
    void SetUp() override {
        const Case& c = GetParam();
        const auto cursor = c.text.rfind('|');
        const auto line = c.text.rfind('\n', cursor) + 1;
        std::string saved = c.text;
        saved.erase(line, c.text.find('\n', cursor) + 1 - line);
        spit(repo() / c.path, saved);
        for (const auto& [path, text] : c.also) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        std::string typed = c.text;
        typed.erase(cursor, 1);
        open(uri(c.path), typed, c.language);
        row_ = static_cast<std::uint32_t>(std::ranges::count(c.text.substr(0, cursor), '\n'));
        column_ = static_cast<std::uint32_t>(cursor - line);
    }

    std::uint32_t row_ = 0;
    std::uint32_t column_ = 0;
};

TEST_P(LspMemberCompletion, OffersTheMembersOfTheReceiver) {
    const auto reply = request("textDocument/completion", at(uri(GetParam().path), row_, column_));
    ASSERT_EQ(reply.error(), 0) << reply.message();
    std::vector<std::string> labels;
    std::string first_detail;
    for (const auto& item : reply.result().require("items").elements()) {
        if (labels.empty() && item.field("detail").present()) {
            first_detail = item.require("detail").as_string();
        }
        labels.emplace_back(item.require("label").as_string());
    }
    EXPECT_EQ(labels, GetParam().offered) << dump(reply);
    if (!GetParam().first_detail.empty()) {
        EXPECT_EQ(first_detail, GetParam().first_detail);
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, LspMemberCompletion, testing::ValuesIn(cases()),
                         [](const auto& test) { return test.param.name; });

class LspCompletionPlaces : public LspNavigation {
protected:
    std::vector<std::string> labels_at(const std::string& path, const std::string& language,
                                       std::string text, const std::string& context = "") {
        const auto cursor = text.find('|');
        const auto line = text.rfind('\n', cursor) + 1; // npos + 1 is 0
        const auto row =
            static_cast<std::uint32_t>(std::ranges::count(text.substr(0, cursor), '\n'));
        text.erase(cursor, 1);
        open(uri(path), text, language);
        std::string params = at(uri(path), row, static_cast<std::uint32_t>(cursor - line));
        if (!context.empty()) {
            params.pop_back();
            params += "," + context + "}";
        }
        const auto reply = request("textDocument/completion", params);
        EXPECT_EQ(reply.error(), 0) << reply.message();
        std::vector<std::string> out;
        for (const auto& item : reply.result().require("items").elements()) {
            out.emplace_back(item.require("label").as_string());
        }
        return out;
    }
};

TEST_F(LspCompletionPlaces, NothingInAStringOrAComment) {
    using None = std::vector<std::string>;
    EXPECT_EQ(labels_at("src/a.ts", "typescript", "const s = \"re|\";\n"), None{});
    EXPECT_EQ(labels_at("src/b.ts", "typescript", "// re|\nconst a = 1;\n"), None{});
    EXPECT_EQ(labels_at("src/c.ts", "typescript", "/* re| */ const a = 1;\n"), None{});
    EXPECT_EQ(labels_at("pkg/d.py", "python", "# re|\nx = 1\n"), None{});
    EXPECT_EQ(labels_at("pkg/e.py", "python", "x = \"\"\"re|\"\"\"\n"), None{});
    EXPECT_EQ(labels_at("src/f.rs", "rust", "fn f() { let s = \"re|\"; }\n"), None{});
    EXPECT_EQ(labels_at("lib/g.go", "go", "package g\n\nvar s = `re|`\n"), None{});
}

TEST_F(LspCompletionPlaces, ANameInWhatAStringInterpolates) {
    const auto labels =
        labels_at("src/i.ts", "typescript", "const region = 1;\nconst s = `a ${reg|}`;\n");
    EXPECT_NE(std::ranges::find(labels, "region"), labels.end());
}

TEST_F(LspCompletionPlaces, AnOperatorThatOnlyLooksLikeAMembersOffersNothing) {
    const std::string typed = R"("context":{"triggerKind":2,"triggerCharacter":">"})";
    EXPECT_EQ(labels_at("src/j.ts", "typescript", "const a = 1;\nconst b = a >|\n", typed),
              std::vector<std::string>{});
}

TEST_F(LspCompletionPlaces, TheSelfOfAStaticMethodHasNothingOfTheClass) {
    const std::string bell = "class Bell:\n    def render(self):\n        return 1\n\n";
    const auto own = labels_at("pkg/own.py", "python",
                               bell + "    def show(self: T):\n        return self.ren|\n");
    EXPECT_EQ(own, std::vector<std::string>{"render"});
    const auto apart =
        labels_at("pkg/apart.py", "python",
                  bell + "    @staticmethod\n    def show(self: str):\n        return self.ren|\n");
    EXPECT_EQ(std::ranges::count(apart, "render"), 0);
}

TEST_F(LspCompletionPlaces, ARelativeImportOffersTheWorkspacesFiles) {
    const auto labels = labels_at("src/k.ts", "typescript", "import { Shape } from \"./sh|\";\n");
    EXPECT_NE(std::ranges::find(labels, "./shapes"), labels.end());
    for (const auto& label : labels) {
        EXPECT_TRUE(label.starts_with("./sh")) << label;
    }
}

TEST_F(LspCompletionPlaces, AParameterAndALocalAreOfferedWhereTheyAreSeen) {
    const auto labels =
        labels_at("src/l.ts", "typescript",
                  "function a(widget: number) { return widget; }\n"
                  "function b(window2: number) { const winner = 1; return wi|; }\n");
    EXPECT_NE(std::ranges::find(labels, "window2"), labels.end());
    EXPECT_NE(std::ranges::find(labels, "winner"), labels.end());
    EXPECT_EQ(std::ranges::find(labels, "widget"), labels.end());
}

} // namespace
} // namespace ulsp::test
