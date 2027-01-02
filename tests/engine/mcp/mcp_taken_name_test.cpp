// A rename to a name that something else has where it is written: `fetch(fetch)` calls the
// parameter from then on, and the program says so when it runs, if at all. So it is not written,
// unless a line of `keep` says that this is meant.
#include "../core/looked_at_clock.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// `load` of the file `made` is renamed to `fetch`.
struct Taken {
    std::string test;
    std::string made;
    std::map<std::string, std::string> files;
    std::vector<std::string> told;     // what stops it: `path:line  code`, by path
    std::vector<std::string> beside{}; // what may stand beside it, and stops nothing
};

std::ostream& operator<<(std::ostream& out, const Taken& c) {
    return out << c.test;
}

const std::string kPython = "def load(x):\n    return x + 1\n";
const std::string kScript = "export function load(x: number) { return x + 1; }\n";

const std::vector<Taken>& cases() {
    static const std::vector<Taken> kCases{
        {"FunctionOfTheUserPython",
         "a.py",
         {{"a.py", kPython},
          {"main.py", "from a import load\n\n\ndef fetch(x):\n    return x * 100\n\n\n"
                      "print(load(3), fetch(3))\n"}},
         {"main.py:4  def fetch(x):"}},
        {"ParameterPython",
         "a.py",
         {{"a.py", kPython},
          {"main.py", "from a import load\n\n\ndef go(fetch):\n    return load(fetch)\n"}},
         {"main.py:4  def go(fetch):"}},
        {"ItsOwnParameterWhereItCallsItselfPython",
         "a.py",
         {{"a.py", "def load(fetch):\n    return load(fetch - 1) if fetch else 0\n"}},
         {"a.py:1  def load(fetch):"}},
        {"FunctionThatCallsItPython",
         "a.py",
         {{"a.py", kPython},
          {"main.py", "from a import load\n\n\ndef fetch(x):\n    return load(x)\n"}},
         {"main.py:4  def fetch(x):"}},
        {"EveryFileThatHasOne",
         "a.py",
         {{"a.py", kPython},
          {"b.py", "from a import load\n\n\ndef go(fetch):\n    return load(fetch)\n"},
          {"c.py", "from a import load\n\n\ndef go():\n    fetch = 1\n    return load(fetch)\n"}},
         {"b.py:4  def go(fetch):", "c.py:5  fetch = 1"}},
        {"ImportTypeScript",
         "a.ts",
         {{"a.ts", kScript},
          {"b.ts", "export function fetch(x: number) { return x; }\n"},
          {"main.ts", "import { load } from './a';\nimport { fetch } from './b';\n"
                      "console.log(load(1), fetch(1));\n"}},
         {"main.ts:2  import { fetch } from './b';"}},
        {"VariableTypeScript",
         "a.ts",
         {{"a.ts", kScript},
          {"main.ts", "import { load } from './a';\nexport function go() {\n"
                      "  const fetch = 1;\n  return load(fetch);\n}\n"}},
         {"main.ts:3  const fetch = 1;"}},
        {"MethodOfTheClassAroundKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "class Box {\n    fun fetch(): Int = 2\n    fun go(): Int = load()\n}\n"}},
         {"main.kt:2  fun fetch(): Int = 2"}},
        {"ParameterThatHidesAFieldJava",
         "Till.java",
         {{"Till.java", "class Till {\n    int load;\n    Till(int fetch) {\n"
                        "        load = fetch;\n    }\n}\n"}},
         {"Till.java:3  Till(int fetch) {"}},
        {"ParameterThatIsCalledKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(fetch: () -> Int): Int {\n    return load()\n}\n"}},
         {"main.kt:1  fun go(fetch: () -> Int): Int {"}},
        {"LocalThatIsCalledKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = { 3 }\n    return load()\n}\n"}},
         {"main.kt:2  val fetch = { 3 }"}},
        {"LocalOfATypeInParenthesesKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt",
           "fun go(): Int {\n    val fetch: (() -> Int) = { 3 }\n    return load()\n}\n"}},
         {"main.kt:2  val fetch: (() -> Int) = { 3 }"}},
        {"NameOfTheBrowserTypeScript",
         "a.ts",
         {{"a.ts", kScript},
          {"main.ts", "import { load } from './a';\nload(1);\nfetch('/till');\n"}},
         {"main.ts:3  fetch('/till');"}},
        {"NameOfNobodyKnowsWherePython",
         "a.py",
         {{"a.py", "from tools import *\n\n\n" + kPython + "\n\nfetch(1)\n"}},
         {"a.py:8  fetch(1)"}},
        {"NearerThanWhoUsesTheOtherTypeScript",
         "a.ts",
         {{"a.ts", "export function fetch(x: number) { return x; }\n"
                   "export function go() {\n  function load(x: number) { return x; }\n"
                   "  return load(1) + fetch(2);\n}\n"}},
         {"a.ts:1  export function fetch(x: number) { return x; }"}},
        {"MethodOfTheClassPython",
         "a.py",
         {{"a.py", "class Till:\n    def load(self):\n        return 1\n\n"
                   "    def fetch(self):\n        return 2\n"}},
         {"a.py:5  method Till.fetch"}},
        {"MethodOfTheObjectTypeScript",
         "a.ts",
         {{"a.ts", "export const kit = {\n  load() { return 1; },\n  low: [{}],\n"
                   "  fetch() { return 2; },\n};\n"}},
         {"a.ts:4  fetch() { return 2; },"}},
        {"KeyOfTheObjectBehindACommentTypeScript",
         "a.ts",
         {{"a.ts", "export const kit = {\n  load() { return 1; }, /* } */\n"
                   "  fetch() { return 2; },\n};\n"}},
         {"a.ts:3  fetch() { return 2; },"}},
        {"KeyOfTheObjectThatIsNoMethodTypeScript",
         "a.ts",
         {{"a.ts", "export const kit = {\n  load() { return 1; },\n  'fetch': 2,\n};\n"}},
         {"a.ts:3  'fetch': 2,"}},
        {"MethodAbovePython",
         "a.py",
         {{"a.py", "from b import Base\n\n\nclass Till(Base):\n    def load(self):\n"
                   "        return 1\n"},
          {"b.py", "class Base:\n    def fetch(self):\n        return 2\n"}},
         {"b.py:2  method Base.fetch, which this one would override"}},
        {"MethodBelowPython",
         "a.py",
         {{"a.py", "class Till:\n    def load(self):\n        return 1\n"},
          {"b.py", "from a import Till\n\n\nclass Low(Till):\n    def fetch(self):\n"
                   "        return 2\n"}},
         {"b.py:5  method Low.fetch, which would override this one"}},
        // `t.fetch()` of a Low is no longer allowed then.
        {"PrivateMethodBelowCpp",
         "a.cpp",
         {{"a.cpp", "struct Till {\n  int load() { return 1; }\n};\nstruct Low : Till {\n"
                    "private:\n  int fetch() { return 2; }\n};\n"
                    "int go(Low t) { return t.load(); }\n"}},
         {"a.cpp:6  method Low::fetch, which would override this one"}},
        // `run()` of the base calls the one below from then on.
        {"PrivateVirtualMethodAboveCpp",
         "a.cpp",
         {{"a.cpp", "class Base {\npublic:\n  int run() { return fetch(); }\nprivate:\n"
                    "  virtual int fetch() { return 2; }\n};\nclass Till : public Base {\n"
                    "  int load() { return 1; }\n};\n"}},
         {"a.cpp:5  method Base::fetch, which this one would override"}},
        {"PrivateVirtualMethodBelowCpp",
         "a.cpp",
         {{"a.cpp", "class Till {\nprivate:\n  virtual int load() { return 1; }\n};\n"
                    "class Low : public Till {\n  int fetch() { return 2; }\n};\n"}},
         {"a.cpp:6  method Low::fetch, which would override this one"}},
        // It compiles, and a call in the class runs another from then on.
        {"PrivateMethodThatHidesTheOneAboveCsharp",
         "Low.cs",
         {{"Base.cs", "public class Base {\n  public int fetch() { return 1; }\n}\n"},
          {"Low.cs", "public class Low : Base {\n  private int load() { return 2; }\n}\n"}},
         {"Base.cs:2  method Base.fetch, which this one would override"}},
        {"PrivateMethodThatHidesTheOneAbovePhp",
         "Low.php",
         {{"Base.php", "<?php\nclass Base {\n  public function fetch() { return 1; }\n}\n"},
          {"Low.php", "<?php\nclass Low extends Base {\n  private function load() { return 2; }\n"
                      "  public function go() { return $this->load(); }\n}\n"}},
         {"Base.php:3  method Base::fetch, which this one would override"}},
        // `t.fetch()` finds the one below first, and may not call it.
        {"PrivateMethodThatHidesTheOneAboveCpp",
         "a.cpp",
         {{"a.cpp", "struct Base {\n  int fetch() { return 1; }\n};\nclass Low : public Base {\n"
                    "  int load() { return 2; }\n};\nint go(Low t) { return t.fetch(); }\n"}},
         {"a.cpp:2  method Base::fetch, which this one would override"}},
        {"FunctionOfThePackageGo",
         "till/a.go",
         {{"till/a.go", "package till\n\nfunc load() int { return 1 }\n"},
          {"till/b.go", "package till\n\nfunc fetch() int { return 2 }\n"}},
         {"till/b.go:3  function fetch"}},
        // What each takes tells them apart, or may.
        {"OverloadJava",
         "Till.java",
         {{"Till.java", "class Till {\n    int load(int a) { return a; }\n"
                        "    int fetch() { return 2; }\n}\n"}},
         {},
         {"Till.java:3  method Till.fetch"}},
        // An object has no name of its own: whether two methods are of one its syntax tells.
        {"MethodOfAnotherObjectTypeScript",
         "a.ts",
         {{"a.ts", "export default {\n  methods: { load() { return 1; } },\n"
                   "  computed: { fetch() { return 2; } },\n};\n"}},
         {},
         {"a.ts:3  method fetch"}},
        {"LocalOfATypeThatNobodyKnowsKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = made()\n    return load()\n}\n"}},
         {},
         {"main.kt:2  val fetch = made()"}},
        {"LocalThatACallOnANumberGivesKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = 1.let { { 3 } }\n    return load()\n}\n"}},
         {},
         {"main.kt:2  val fetch = 1.let { { 3 } }"}},
        {"LocalThatACallOnTheNextLineGivesKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = \"a\"\n        .let { { 3 } }\n"
                      "    return load()\n}\n"}},
         {},
         {"main.kt:2  val fetch = \"a\""}},
        {"LocalThatIsGivenByAFunctionCalledFunKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = fund(3)\n    return load()\n}\n"}},
         {},
         {"main.kt:2  val fetch = fund(3)"}},
        // Counter-examples: nothing of that name is in sight there, or it is a name of another
        // kind.
        {"LocalThatIsANumberOrAStringKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(): Int {\n    val fetch = 3.5 // three\n    return load()\n}\n"
                      "fun far(): Int {\n    val fetch = \"a b\"\n    return load()\n}\n"
                      "fun low(): Int { val fetch = 3; return load() }\n"}},
         {}},
        {"ParameterThatIsNotCalledKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt", "fun go(fetch: Int): Int {\n    return load() + fetch\n}\n"}},
         {}},
        {"LocalOfATypeThatHasAFunctionInItKotlin",
         "a.kt",
         {{"a.kt", "fun load(): Int = 1\n"},
          {"main.kt",
           "fun go(fetch: (List<() -> Int>)): Int {\n    return load() + fetch.size\n}\n"}},
         {}},
        {"NearerThanAnotherTypeScript",
         "a.ts",
         {{"a.ts", "export function fetch(x: number) { return x; }\n"
                   "export function go() {\n  function load(x: number) { return x; }\n"
                   "  return load(1);\n}\n"}},
         {}},
        {"PrivateMethodAboveJava",
         "Till.java",
         {{"Till.java", "class Till extends Base {\n    int load() { return 1; }\n}\n"},
          {"Base.java", "class Base {\n    private int fetch() { return 2; }\n}\n"}},
         {}},
        {"FunctionOfAnotherPackageGo",
         "till/a.go",
         {{"till/a.go", "package till\n\nfunc load() int { return 1 }\n"},
          {"bank/b.go", "package bank\n\nfunc fetch() int { return 2 }\n"}},
         {}},
        {"ItsOwnParameterPython",
         "a.py",
         {{"a.py", "def load(fetch):\n    return fetch\n\n\nload(1)\n"}},
         {}},
        {"VariableOfAnotherFunctionPython",
         "a.py",
         {{"a.py", kPython},
          {"main.py", "from a import load\n\n\ndef go(x):\n    return load(x)\n\n\n"
                      "def other(fetch):\n    return fetch\n"}},
         {}},
        {"MethodPython",
         "a.py",
         {{"a.py", kPython},
          {"main.py",
           "from a import load\n\n\nclass Box:\n    def fetch(self):\n        return 1\n\n"
           "    def go(self):\n        return load(1)\n"}},
         {}},
        {"KeyOfTheObjectAroundTypeScript",
         "a.ts",
         {{"a.ts", kScript},
          {"main.ts", "import { load } from './a';\n"
                      "export const api = { fetch: 1, go() { return load(1); } };\n"}},
         {}},
        {"MethodBesideAFunctionPython",
         "a.py",
         {{"a.py", "class Till:\n    def load(self):\n        return 1\n\n\n"
                   "def fetch(x):\n    return x\n"}},
         {}},
        {"ImportedByThatNamePython",
         "a.py",
         {{"a.py", kPython}, {"main.py", "from a import load as fetch\n\nprint(fetch(1))\n"}},
         {}},
        {"ModuleRust",
         "src/lib.rs",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "mod fetch {}\nfn load() -> i32 { 1 }\npub fn go() -> i32 { load() }\n"}},
         {}},
        {"VariablePhp",
         "a.php",
         {{"a.php", "<?php\nfunction load($x) { return $x + 1; }\n"},
          {"main.php", "<?php\nrequire 'a.php';\nfunction go($fetch) { return load($fetch); }\n"}},
         {}},
    };
    return kCases;
}

const std::string kTaken = "`fetch` is something else there too";

/// The list of an answer that says `how` they are.
std::string listed(const std::string& how, const std::vector<std::string>& lines) {
    std::string out = kTaken + how + " (" + std::to_string(lines.size()) + "):\n";
    for (const auto& line : lines) {
        out += "- " + line + "\n";
    }
    return out;
}

class EngineMcpTakenName : public McpFixture, public ::testing::WithParamInterface<Taken> {
protected:
    std::string rename(const std::string& more) {
        return call("rename", R"({"handle":")" + GetParam().made + R"(:load","new_name":"fetch")" +
                                  more + "}")
            .text;
    }

    void serve() {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }

    /// Nothing was written.
    void untouched() const {
        for (const auto& [path, text] : GetParam().files) {
            EXPECT_EQ(slurp(repo() / path), text);
        }
    }
};

TEST_P(EngineMcpTakenName, StopsWhatWouldMeanSomethingElse) {
    const Taken& c = GetParam();
    serve();
    const auto done = rename(R"(,"apply":true)");
    if (c.told.empty()) {
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        const auto list = listed(", and may stand beside it", c.beside);
        EXPECT_EQ(done.find(c.beside.empty() ? kTaken : list) == std::string::npos,
                  c.beside.empty())
            << list << "\n in\n"
            << done;
        return;
    }
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("`fetch` is something else at " + std::to_string(c.told.size()) + " place"),
              std::string::npos)
        << done;
    const auto list = listed(", and one of them hides the other", c.told);
    EXPECT_NE(done.find(list), std::string::npos) << list << "\n in\n" << done;
    EXPECT_EQ(done.find("\nnext: "), std::string::npos) << "no call gets past it\n" << done;
    untouched();
}

// A guess that is allowed says nothing of it, nor does a file that is kept. Its line does.
TEST_P(EngineMcpTakenName, PassesOnlyWhereTheCallerNamesIt) {
    const Taken& c = GetParam();
    if (c.told.empty()) {
        return;
    }
    serve();
    const auto guess = rename(R"(,"apply":true,"allow_heuristic":true)");
    EXPECT_TRUE(guess.starts_with("status: refused\n")) << guess;
    untouched();
    std::string places;
    for (const auto& line : c.told) {
        places += (places.empty() ? "\"" : ",\"") + line.substr(0, line.find(' ')) + '"';
    }
    const auto done = rename(R"(,"apply":true,"keep":[)" + places + "]");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    const auto list = listed(", as keep says that it may be", c.told);
    EXPECT_NE(done.find(list), std::string::npos) << list << "\n in\n" << done;
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpTakenName, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

class EngineMcpTakenByAnImport : public McpFixture {};

// Both names stand in one statement, and in the file that hands both on.
TEST_F(EngineMcpTakenByAnImport, IsToldWhereOneStatementTakesBoth) {
    const std::map<std::string, std::string> files{
        {"a.ts", kScript},
        {"b.ts", "export function fetch(x: number) { return x; }\n"},
        {"api.ts", "export { load } from './a';\nexport { fetch } from './b';\n"},
        {"main.ts", "import { load, fetch } from './api';\nconsole.log(load(1), fetch(1));\n"}};
    for (const auto& [path, text] : files) {
        spit(repo() / path, text);
    }
    start();
    const auto done =
        call("rename", R"({"handle":"a.ts:load","new_name":"fetch","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    const auto list = listed(", and one of them hides the other",
                             {"api.ts:2  export { fetch } from './b';",
                              "main.ts:1  import { load, fetch } from './api';"});
    EXPECT_NE(done.find(list), std::string::npos) << list << "\n in\n" << done;
    for (const auto& [path, text] : files) {
        EXPECT_EQ(slurp(repo() / path), text);
    }
}

class EngineMcpTakenByAMember : public McpFixture {};

// `t.fetch()` is asked of what `t` is, whatever function the file has.
TEST_F(EngineMcpTakenByAMember, IsNotTold) {
    spit(repo() / "a.py", "class Till:\n    def load(self):\n        return 1\n");
    spit(repo() / "main.py", "from a import Till\n\n\ndef fetch(x):\n    return Till().load()\n");
    start();
    const auto done =
        call("rename", R"({"handle":"Till.load","new_name":"fetch","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(done.find("is something else there too"), std::string::npos) << done;
}

class EngineMcpTakenLate : public McpFixture {
protected:
    LookedAtClock stepping_;
};

// The search comes first, and may leave nothing of the time. This reads no file that is not edited,
// and is done to its end as the edits are: of a name in thousands of files the search takes all
// there is each time, and an answer that did not look would say so for good.
TEST_F(EngineMcpTakenLate, IsToldHoweverLittleTimeTheSearchLeft) {
    std::string use = "from a import load\n\n\ndef all():\n";
    for (int i = 0; i < 300; ++i) { // a look at the clock for each
        use += "    load(1)\n";
    }
    use += "\n\ndef go(fetch):\n    load(fetch)\n"; // which is the last that is looked at
    spit(repo() / "a.py", kPython);
    spit(repo() / "main.py", use);
    tool_clock_ = &stepping_;
    start(true, std::chrono::minutes{10});
    const std::string ask = R"({"handle":"a.py:load","new_name":"fetch"})";
    int told = 0;
    int refused = 0;
    for (std::int64_t step = 100;; step += step / 10) {
        stepping_.step = step;
        const auto answer = call("rename", ask).text;
        stepping_.step = 1;
        if (!answer.starts_with("status: preview\n") ||
            answer.find("the search for") != std::string::npos) {
            break; // the search itself was cut, and says that
        }
        ++told;
        ASSERT_NE(answer.find("\n- main.py:307  def go(fetch):\n"), std::string::npos)
            << step << '\n'
            << answer;
        EXPECT_NE(answer.find("so apply is refused"), std::string::npos) << answer;
        stepping_.step = step;
        const auto done =
            call("rename", R"({"handle":"a.py:load","new_name":"fetch","apply":true})").text;
        stepping_.step = 1;
        ASSERT_TRUE(done.starts_with("status: refused\n")) << step << '\n' << done;
        // Or the search before this was cut, and it says that.
        const bool collides = done.find("\n- main.py:307  def go(fetch):\n") != std::string::npos;
        const bool cut = done.find("took all the time of this answer") != std::string::npos;
        ASSERT_TRUE(collides || cut) << step << '\n' << done;
        refused += collides ? 1 : 0;
        ASSERT_EQ(slurp(repo() / "main.py"), use);
        ASSERT_EQ(slurp(repo() / "a.py"), kPython);
    }
    EXPECT_GT(told, 10);
    EXPECT_GT(refused, 10);
}

} // namespace
} // namespace ulsp::test
