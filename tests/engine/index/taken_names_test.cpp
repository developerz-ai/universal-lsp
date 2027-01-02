// What else has the name that a rename gives (index/taken_names.hpp), and that a file which was not
// read for it is told, never passed over.
#include "analysis/parse/time_limit.hpp"
#include "index/side_by_side.hpp"
#include "index/taken_names.hpp"
#include "index/type_scopes.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class TakenNames : public NameUses {
protected:
    /// `load` of a.py, or `of`, which is to be called `fetch`, or `now`, in every file that has it.
    indexer::TakenNames taken(const indexer::NameScan& scan, const std::string& of = "a.py:load",
                              const std::string& now = "fetch") const {
        const auto asked = node(of);
        std::vector<indexer::SitePlace> places;
        for (const auto& s : indexer::settled_sites(*snap_, asked, {.root = repo()})) {
            places.push_back({s.file, s.begin});
        }
        return indexer::taken_names(*snap_, asked, places, now, scan);
    }

    Lines declared(const indexer::TakenNames& found) const {
        Lines out;
        for (const auto& use : found.declared) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    Lines beside(const indexer::TakenNames& found) const {
        Lines out;
        for (const auto& use : found.beside) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    Lines unread(const indexer::TakenNames& found) const {
        Lines out;
        for (const auto file : found.unread) {
            out.insert(snap_->files()[file]->path);
        }
        return out;
    }
};

const std::string kUses = "from a import load\n\n\ndef go(fetch):\n    return load(fetch)\n";
const Files kFour{{"a.py", "def load(x):\n    return x\n"},
                  {"b.py", kUses},
                  {"c.py", kUses},
                  {"d.py", "from a import load\n\nprint(load(1))\n"}};

TEST_F(TakenNames, AreToldOfEachFile) {
    load(kFour);
    const auto found = taken({.root = repo()});
    EXPECT_EQ(declared(found), (Lines{"b.py:4", "c.py:4"}));
    EXPECT_EQ(unread(found), Lines{});
}

TEST_F(TakenNames, AFileThatIsAnotherSinceItWasIndexedIsNamed) {
    load(kFour);
    spit(repo() / "b.py", "import os\n" + kUses);
    spit(repo() / "d.py", "from a import load\n\nprint(load(1), 2)\n");
    const auto found = taken({.root = repo()});
    EXPECT_EQ(declared(found), Lines{"c.py:4"});
    EXPECT_EQ(unread(found), Lines{"b.py"}) << "d.py has no such word";
}

TEST_F(TakenNames, WhatIsLeftWhenTheTimeIsUpIsNamed) {
    load(kFour);
    std::size_t cut = 0;
    for (std::size_t most = 0;; ++most) {
        ASSERT_LT(most, 1000U) << "it does not come to an end";
        std::size_t polls = 0;
        const auto found = taken({.root = repo(), .expired = [&] { return ++polls > most; }});
        Lines files = unread(found);
        cut += files.empty() ? 0U : 1U;
        for (const auto& line : declared(found)) {
            files.insert(line.substr(0, line.find(':')));
        }
        EXPECT_EQ(files, (Lines{"b.py", "c.py"})) << "after " << most << " polls";
        if (polls <= most) {
            EXPECT_EQ(unread(found), Lines{});
            break;
        }
    }
    EXPECT_GT(cut, 0U) << "nothing was cut, so nothing was tested";
}

TEST_F(TakenNames, AFileThatTakesTooLongIsNamed) {
    load(kFour);
    // An hour goes by from one look to the next.
    const analysis::parse::TimeLimit::ByClock slow([]() noexcept -> std::chrono::nanoseconds {
        static thread_local std::chrono::hours now{0};
        return now += std::chrono::hours{1};
    });
    const auto found = taken({.root = repo()});
    EXPECT_EQ(unread(found), (Lines{"b.py", "c.py"}));
}

// The list in `template <class U> class TT` is that of `TT`: the function sees `TT`, and no `U`.
TEST_F(TakenNames, ATypeParameterThatIsATemplateHasItsOwnSeenByNobodyElse) {
    load({{"a.cpp", "struct Till {};\ntemplate <template <class U> class TT>\n"
                    "void put(TT<int> t, Till i) {}\n"}});
    EXPECT_EQ(declared(taken({.root = repo()}, "a.cpp:Till", "TT")), Lines{"a.cpp:2"});
    EXPECT_EQ(declared(taken({.root = repo()}, "a.cpp:Till", "U")), Lines{});
}

// The grammar has one name for the two lists.
TEST_F(TakenNames, WhatATypeOfPythonIsGivenDeclaresNothing) {
    load({{"a.py", "class Till:\n    pass\n\n\nclass T:\n    pass\n\n\n"
                   "def put(x: dict[Till, T]):\n    pass\n\n\n"
                   "def low[N](x: N, i: Till):\n    pass\n"}});
    EXPECT_EQ(declared(taken({.root = repo()}, "a.py:Till", "T")), Lines{"a.py:5"});
    EXPECT_EQ(declared(taken({.root = repo()}, "a.py:Till", "N")), Lines{"a.py:13"});
}

// A call runs a value of Kotlin whose type says that it is a function, by the name that its library
// has for one too, and may run one of a type that nobody here knows all of.
TEST_F(TakenNames, AVariableOfKotlinIsCalledWhereItsTypeMayBe) {
    load({{"a.kt", "fun load(): Int = 1\n"},
          {"b.kt", "import kotlin.reflect.KFunction0\n"
                   "import lib.Work\n"
                   "interface Task : () -> Int\n"
                   "open class Job { operator fun invoke() = 3 }\n"
                   "class Low : Job()\n"
                   "class Desk\n"
                   "fun a(fetch: kotlin.Function0<Int>) = load()\n"
                   "fun b(fetch: KFunction0<Int>) = load()\n"
                   "fun c(fetch: () -> Int) = load()\n"
                   "fun d(fetch: Work) = load()\n"
                   "fun e(fetch: Task) = load()\n"
                   "fun f(fetch: Low) = load()\n"
                   "fun <T : Task> g(fetch: T) = load()\n"
                   "fun h(fetch: Desk) = load()\n"
                   "fun i(fetch: Map<Int, Work>) = load()\n"}});
    const auto found = taken({.root = repo()}, "a.kt:load");
    EXPECT_EQ(declared(found), (Lines{"b.kt:7", "b.kt:8", "b.kt:9"}));
    EXPECT_EQ(beside(found), (Lines{"b.kt:10", "b.kt:11", "b.kt:12", "b.kt:13"}));
}

// `Job(1)` makes one: a function of that name beside it is defined twice. A struct whose fields
// have names is made by no call.
TEST_F(TakenNames, AStructOfRustThatACallMakesHasTheNameOfAFunctionToo) {
    const auto with = [&](const std::string& made) {
        load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
              {"src/lib.rs", made + "\nfn make() -> u32 { 1 }\npub fn run() -> u32 { make() }\n"}});
        return declared(taken({.root = repo()}, "src/lib.rs:make", "Job"));
    };
    EXPECT_EQ(with("pub struct Job(u32);"), Lines{"src/lib.rs:1"});
    EXPECT_EQ(with("pub struct Job;"), Lines{"src/lib.rs:1"});
    EXPECT_EQ(with("pub struct Job { at: u32 }"), Lines{});
    EXPECT_EQ(with("pub enum Job { Low(u32) }"), Lines{});
}

// What the base has that is past those looked for nobody can say, as of one that is not here.
TEST_F(TakenNames, ATypeOfMoreBasesThanAreLookedForIsOpenEnded) {
    std::string text = "from lib import Base\n\n\nclass C0(Base):\n    pass\n\n\n"
                       "class D0:\n    pass\n";
    for (int i = 1; i <= 70; ++i) {
        text += "\n\nclass C" + std::to_string(i) + "(C" + std::to_string(i - 1) + "):\n    pass\n";
    }
    load({{"a.py", text + "\n\nclass D1(D0):\n    pass\n"}});
    indexer::TypeScopes scopes(*snap_);
    const auto open = [&](const std::string& type) {
        return scopes.open_ended(snap_->graph().canonical(node(type)));
    };
    EXPECT_FALSE(open("D1"));
    EXPECT_TRUE(open("C1"));
    EXPECT_TRUE(open("C70"));
}

// A base of vscode has 7,000 below it. After 4,096 the rest was left out, and nothing said so.
TEST_F(TakenNames, AllBelowATypeAreFound) {
    std::string text = "class Base:\n    pass\n";
    for (int i = 0; i < 4200; ++i) {
        text += "\n\nclass C" + std::to_string(i) + "(Base):\n    pass\n";
    }
    load({{"a.py", text + "\n\nclass Last(C0):\n    pass\n"}});
    indexer::TypeScopes scopes(*snap_);
    EXPECT_EQ(scopes.below(snap_->graph().canonical(node("Base"))).size(), 4201U);
}

/// How a language writes `Base` with a member `{up}{upper}` and `Till` below it with
/// `{low}{lower}`, and who may use either: `open`, `shut` of a private one.
struct Line {
    std::string language;
    std::string file;
    std::string code;
    std::string open;
    std::string shut;
    bool shut_has_none = true; // no type below has a private one
};

std::vector<Line> lines() {
    return {
        {"java", "s/A.java",
         "package s;\nclass Base {\n  {up}int {upper}() { return 1; }\n}\n"
         "class Till extends Base {\n  {low}int {lower}() { return 2; }\n}\n",
         "public ", "private "},
        {"csharp", "A.cs",
         "public class Base {\n  {up}int {upper}() { return 1; }\n}\n"
         "public class Till : Base {\n  {low}int {lower}() { return 2; }\n}\n",
         "protected ", "private "},
        {"csharp, where no word is private", "A.cs",
         "public class Base {\n  {up}int {upper}() { return 1; }\n}\n"
         "public class Till : Base {\n  {low}int {lower}() { return 2; }\n}\n",
         "public ", ""},
        {"php", "a.php",
         "<?php\nclass Base {\n  {up}function {upper}() { return 1; }\n}\n"
         "class Till extends Base {\n  {low}function {lower}() { return 2; }\n}\n",
         "public ", "private "},
        {"kotlin", "a.kt",
         "package s\n\nopen class Base {\n  {up}fun {upper}(): Int = 1\n}\n"
         "class Till : Base() {\n  {low}fun {lower}(): Int = 2\n}\n",
         "", "private "},
        {"scala", "a.scala",
         "package s\nclass Base {\n  {up}def {upper}(): Int = 1\n}\n"
         "class Till extends Base {\n  {low}def {lower}(): Int = 2\n}\n",
         "", "private "},
        {"typescript, whose word is gone when it runs", "a.ts",
         "class Base {\n  {up}{upper}() { return 1; }\n}\n"
         "class Till extends Base {\n  {low}{lower}() { return 2; }\n}\n",
         "", "private ", false},
    };
}

std::string filled(std::string text, const std::vector<std::pair<std::string, std::string>>& with) {
    for (const auto& [mark, word] : with) {
        for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark)) {
            text.replace(at, mark.size(), word);
        }
    }
    return text;
}

// What a type below calls as a member of its base is called takes that one's place, private or not:
// C# compiles it and means something else, PHP stops, and a base of TypeScript calls it. Only a
// private one above is nobody's below. It was the other way round: a private one below was passed.
TEST_F(TakenNames, WhatAPrivateMemberHidesIsSaidByTheOneAbove) {
    for (const Line& line : lines()) {
        for (const auto& up : {line.open, line.shut}) {
            for (const auto& low : {line.open, line.shut}) {
                const bool hides = up != line.shut || !line.shut_has_none;
                for (const bool lower_is_renamed : {true, false}) {
                    SCOPED_TRACE(line.language + ": `" + up + "` above `" + low + "`, the " +
                                 (lower_is_renamed ? "lower" : "upper") + " one is renamed");
                    const auto upper = lower_is_renamed ? "total" : "sum";
                    load({{line.file,
                           filled(line.code, {{"{up}", up},
                                              {"{low}", low},
                                              {"{upper}", upper},
                                              {"{lower}", lower_is_renamed ? "sum" : "total"}})}});
                    const std::vector<std::uint32_t> renamed{node("sum")};
                    const auto found = indexer::taken_beside(*snap_, renamed, "total");
                    ASSERT_EQ(found.size(), hides ? 1U : 0U);
                    if (hides) {
                        EXPECT_TRUE(found[0].one);
                        EXPECT_EQ(found[0].where, lower_is_renamed
                                                      ? indexer::TakenBeside::Where::above
                                                      : indexer::TakenBeside::Where::below);
                    }
                }
            }
        }
    }
}

/// `sum` of Till, private, and a `total` of what it is built on.
struct Above {
    std::string what;
    Files files;
    std::size_t found = 0;
    bool one = true;
};

TEST_F(TakenNames, WhoHasAMemberWithoutAWordForIt) {
    const auto java = [](const std::string& package, const std::string& built) {
        return "package " + package + ";\npublic abstract class Till " + built +
               " {\n  private int sum() { return 2; }\n}\n";
    };
    const std::string base = "package a;\npublic class Base {\n  int total() { return 1; }\n}\n";
    const auto swift = [](const std::string& word) {
        return "class Base {\n  " + word + "var total = 1\n}\n";
    };
    const std::string till = "class Till: Base {\n  private var sum = 2\n}\n";
    const std::vector<Above> cases{
        {"Java's package", {{"a/Base.java", base}, {"a/Till.java", java("a", "extends Base")}}, 1},
        {"another package of Java's has none",
         {{"a/Base.java", base}, {"b/Till.java", java("b", "extends a.Base")}},
         0},
        {"what an interface of Java's says is public",
         {{"a/Base.java", "package a;\npublic interface Base {\n  int total();\n}\n"},
          {"b/Till.java", java("b", "implements a.Base")}},
         1},
        {"and one of C#'s",
         {{"a.cs", "interface IBase {\n  int total();\n}\n"
                   "abstract class Till : IBase {\n  int sum() { return 2; }\n}\n"}},
         1},
        {"a property that a record of C#'s has by its parameter",
         {{"a.cs", "record Base(\n  int total);\n"
                   "record Till(int x) : Base(x) {\n  private int sum => 2;\n}\n"}},
         1},
        {"Swift", {{"Sources/App/a.swift", swift("")}, {"Sources/App/b.swift", till}}, 1},
        {"another file of Swift's",
         {{"Sources/App/a.swift", swift("fileprivate ")}, {"Sources/App/b.swift", till}},
         0},
        {"`fileprivate`, which is `private` in the index",
         {{"a.swift", swift("fileprivate ") + till}},
         1,
         false},
        {"C++ looks for the name before it asks who may use it",
         {{"a.cpp", "class Base {\npublic:\n  int total() { return 1; }\n};\n"
                    "class Till : public Base {\n  int sum() { return 2; }\n};\n"}},
         1},
        {"a static one of Ruby's is another name",
         {{"a.rb", "class Base\n  def self.total\n    1\n  end\nend\n"
                   "class Till < Base\n  private\n\n  def sum\n    2\n  end\nend\n"}},
         0},
    };
    for (const Above& each : cases) {
        SCOPED_TRACE(each.what);
        load(each.files);
        const std::vector<std::uint32_t> renamed{node("sum")};
        const auto found = indexer::taken_beside(*snap_, renamed, "total");
        ASSERT_EQ(found.size(), each.found);
        if (!found.empty()) {
            EXPECT_EQ(found[0].one, each.one);
        }
    }
}

/// Two definitions of one workspace, to be called the same.
class SideBySide : public TakenNames {
protected:
    indexer::DefinedIn defined(const std::string& spec) const {
        const auto row = snap_->graph().ref(node(spec)).row;
        return {&snap_->files()[snap_->row_file(row)]->extracted->surface(), snap_->row_def(row)};
    }
};

// `till.fetch()` tries the value, `&` of it, `&mut` of it, and with each what the type has itself
// before what a trait gives it. One may stand beside the other was said of both, and applied.
TEST_F(SideBySide, WhatATypeOfRustHasItselfHidesWhatATraitGivesIt) {
    using Side = indexer::SideBySide;

    struct Pair {
        std::string given; // how the trait's takes `self`, and what else
        std::string own;
        Side side;
        std::string type = "pub struct Till;";
        std::string of = "Till";
    };

    const std::vector<Pair> pairs{
        {"&self", "&self", Side::hidden},
        {"&mut self", "&mut self", Side::hidden},
        {"self", "self", Side::hidden},
        {"&self", "&self, size: i32", Side::hidden}, // no call chooses by what else it takes
        {"", "size: i32", Side::hidden},             // `Till::fetch()`
        {"", "&self", Side::hidden},
        {"self", "&self", Side::perhaps}, // a `Till` runs the trait's, a `&Till` its own
        {"&self", "self", Side::perhaps},
        {"&self", "size: i32", Side::perhaps},
        {"self: Box<Self>", "self: Box<Self>", Side::perhaps},                   // not told
        {"&self", "&self", Side::perhaps, "pub struct Till<T>(T);", "Till<u8>"}, // of one `Till`
    };
    for (const Pair& pair : pairs) {
        SCOPED_TRACE("fn load(" + pair.given + "), fn fetch(" + pair.own + ") of " + pair.of);
        load({{"Cargo.toml",
               "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
              {"src/lib.rs", "pub trait Load {\n    fn load(" + pair.given + ") -> i32;\n}\n" +
                                 pair.type + "\nimpl Load for " + pair.of + " {\n    fn load(" +
                                 pair.given + ") -> i32 {\n        1\n    }\n}\nimpl " + pair.of +
                                 " {\n    pub fn fetch(" + pair.own +
                                 ") -> i32 {\n        2\n    }\n}\n"}});
        const auto given = defined("src/lib.rs:Till::load");
        const auto own = defined("src/lib.rs:Till::fetch");
        ASSERT_EQ(given.facts->receiver_of(given.def), "Load");
        EXPECT_EQ(indexer::side_by_side(given, own), pair.side);
        EXPECT_EQ(indexer::side_by_side(own, given), pair.side);
        const std::vector<std::uint32_t> renamed{node("src/lib.rs:Till::load")};
        const auto found = indexer::taken_beside(*snap_, renamed, "fetch");
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found[0].one, pair.side == Side::hidden);
    }
}

// Who renames is told whether a call of the one may run the other from then on.
TEST_F(SideBySide, ACallMayRunWhatTakesAsManyArguments) {
    load({{"Till.java", "class Till {\n  int size;\n  int load(Object a) { return 1; }\n"
                        "  int fetch(String a) { return 2; }\n"
                        "  int stow(String a, int b) { return 3; }\n"
                        "  int many(Integer... a) { return 4; }\n"
                        "  int same(Object b) { return 5; }\n"
                        "  int plain(int a) { return 6; }\n"
                        "  int boxed(Integer a) { return 7; }\n"
                        "  int both(int a, String b) { return 8; }\n}\n"},
          {"Shed.cs", "class Shed {\n  int Load(int a) { return 1; }\n"
                      "  int Fetch(string a, int b = 1) { return 2; }\n"
                      "  int Stow(string a, int b) { return 3; }\n"
                      "  int Both(int b, string a) { return 5; }\n}\nstatic class More {\n"
                      "  public static int Far(this Shed shed, string a) { return 4; }\n}\n"},
          {"Quay.kt", "class Quay {\n    val size: () -> Int = { 1 }\n"
                      "    fun load(a: Int): Int = a\n"
                      "    fun fetch(a: String, b: Int = 1): Int = b\n"
                      "    fun stow(a: String, b: Int): Int = b\n}\n"},
          {"dock.hpp", "struct Dock {\n  int load(int a) { return a; }\n"
                       "  int stow(int a, char b) { return a; }\n"
                       "  int any(char a, ...) { return a; }\n};\n"},
          {"a.py", "class Box:\n    def load(self):\n        return 1\n\n"
                   "    def stow(self, a):\n        return 2\n"},
          {"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub struct Desk;\npub trait One {\n    fn load(&self);\n}\n"
                         "pub trait Two {\n    fn stow(&self);\n}\nimpl One for Desk {\n"
                         "    fn load(&self) {}\n}\nimpl Two for Desk {\n    fn stow(&self) {}\n}\n"
                         "impl Desk {\n    pub fn shut(&self, a: i32) {}\n}\n"}});

    struct Call {
        std::string one;
        std::string other;
        std::optional<bool> may;
    };

    const std::vector<Call> calls{
        {"Till.java:Till.load", "Till.java:Till.fetch", true},
        {"Till.java:Till.load", "Till.java:Till.stow", false},
        {"Till.java:Till.stow", "Till.java:Till.many", true},
        {"Till.java:Till.load", "Till.java:Till.same", true},  // one hides the other
        {"Till.java:Till.load", "Till.java:Till.size", false}, // a field is another name
        {"Till.java:Till.load", "Till.java:Till.plain", true}, // `1` is an Object
        {"Till.java:Till.plain", "Till.java:Till.fetch", false},
        {"Till.java:Till.boxed", "Till.java:Till.fetch", true}, // `null`
        {"Till.java:Till.both", "Till.java:Till.stow", false},
        {"Shed.cs:Shed.Load", "Shed.cs:Shed.Fetch", false},
        {"Shed.cs:Shed.Both", "Shed.cs:Shed.Stow", true}, // `Both(a: "x", b: 1)`
        {"Shed.cs:Shed.Load", "Shed.cs:Shed.Stow", false},
        {"Shed.cs:Shed.Load", "Shed.cs:More.Far", std::nullopt}, // it is given a Shed too
        {"Quay.kt:Quay.load", "Quay.kt:Quay.fetch", false},
        {"Quay.kt:Quay.load", "Quay.kt:Quay.stow", false},
        {"Quay.kt:Quay.load", "Quay.kt:Quay.size", std::nullopt}, // it holds a function
        {"dock.hpp:Dock::load", "dock.hpp:Dock::stow", false},
        {"dock.hpp:Dock::load", "dock.hpp:Dock::any", true},
        {"a.py:Box.load", "a.py:Box.stow", true}, // the later one is all that is left
        {"src/lib.rs:Desk::load", "src/lib.rs:Desk::stow", std::nullopt},
        {"src/lib.rs:Desk::load", "src/lib.rs:Desk::shut", true},
    };
    for (const Call& call : calls) {
        const auto one = defined(call.one);
        const auto other = defined(call.other);
        EXPECT_EQ(indexer::may_take_one_call(one, other), call.may)
            << call.one << " " << call.other;
        EXPECT_EQ(indexer::may_take_one_call(other, one), call.may)
            << call.other << " " << call.one;
    }
}

} // namespace
} // namespace ulsp::test
