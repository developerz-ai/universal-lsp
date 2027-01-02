// What else has the name that a rename gives (index/taken_names.hpp), and that a file which was not
// read for it is told, never passed over.
#include "analysis/parse/time_limit.hpp"
#include "index/taken_names.hpp"
#include "index/type_scopes.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <set>
#include <string>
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

} // namespace
} // namespace ulsp::test
