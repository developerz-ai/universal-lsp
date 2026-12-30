// A rename to a name that something else has where it is written: `fetch(fetch)` calls the
// parameter from then on, and the program says so when it runs, if at all.
#include "engine/core/clock.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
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
    std::vector<std::string> told; // `path:line  code`, by path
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
        // Counter-examples: nothing of that name is in sight there, or it is a name of another
        // kind.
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

class EngineMcpTakenName : public McpFixture, public ::testing::WithParamInterface<Taken> {};

TEST_P(EngineMcpTakenName, IsToldInEachFileThatIsGivenIt) {
    const Taken& c = GetParam();
    for (const auto& [path, text] : c.files) {
        spit(repo() / path, text);
    }
    start();
    const auto done =
        call("rename", R"({"handle":")" + c.made + R"(:load","new_name":"fetch","apply":true})")
            .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    const std::string title =
        "`fetch` is something else there too, and one of them hides the other";
    if (c.told.empty()) {
        EXPECT_EQ(done.find(title), std::string::npos) << done;
        return;
    }
    std::string list = title + " (" + std::to_string(c.told.size()) + "):\n";
    for (const auto& line : c.told) {
        list += "- " + line + "\n";
    }
    EXPECT_NE(done.find(list), std::string::npos) << list << "\n in\n" << done;
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpTakenName, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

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

/// A clock that every look at moves on by `step` milliseconds.
class SteppingClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{std::chrono::milliseconds{at_ += step}};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override { return {}; }

    std::atomic<std::int64_t> step{1};

private:
    mutable std::atomic<std::int64_t> at_{0};
};

class EngineMcpTakenLate : public McpFixture {
protected:
    const std::unique_ptr<SteppingClock> stepping_ = std::make_unique<SteppingClock>();
};

// The search comes first, and what it leaves of the time may not do for this one. A rename takes no
// longer for it, and an answer that did not look says so.
TEST_F(EngineMcpTakenLate, IsToldOfTheFilesThatWereNotRead) {
    std::string use = "from a import load\n\n\ndef go(fetch):\n";
    for (int i = 0; i < 300; ++i) { // a look at the clock for each
        use += "    load(fetch)\n";
    }
    spit(repo() / "a.py", kPython);
    spit(repo() / "main.py", use);
    tool_clock_ = stepping_.get();
    start(true, std::chrono::minutes{10});
    const std::string own = "\n- main.py:4  def go(fetch):\n";
    const std::string ask = R"({"handle":"a.py:load","new_name":"fetch"})";
    EXPECT_NE(call("rename", ask).text.find(own), std::string::npos);
    int late = 0;
    for (std::int64_t step = 100;; step += step / 10) {
        stepping_->step = step;
        const auto answer = call("rename", ask).text;
        stepping_->step = 1;
        if (!answer.starts_with("status: preview\n") ||
            answer.find("apply is refused") != std::string::npos) {
            break; // the search itself was cut, and says that
        }
        const bool unread = answer.find("of its own, in time or since it changed (1 file):\n"
                                        "- main.py\n") != std::string::npos;
        late += unread ? 1 : 0;
        ASSERT_TRUE(unread || answer.find(own) != std::string::npos) << step << '\n' << answer;
    }
    EXPECT_GT(late, 0) << "no step left the search its time and took it from this";
}

} // namespace
} // namespace ulsp::test
