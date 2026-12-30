// What `fun held() = kit(1)` gives is the type of the `kit` that `held` sees. Where the value is
// read the name may be another function's, of the class or the function around: that one says
// nothing.
#include "edge_cases.hpp"

#include <map>
#include <ostream>
#include <string>

namespace {

using ulsp::analysis::test::EdgeCase;
using Files = std::map<std::string, std::string>;

const std::string kTypes = "class Kit { fun read() = 1 }\nclass Kot { fun read() = 1 }\n";
const std::string kSeveral = "class Use {\n  fun kit(a: Int): Kit = Kit()\n"
                             "  fun kit(a: String): Kit = Kit()\n  fun held() = kit(1)\n"
                             "  fun own(u: Use) { u.held().read() }\n}\n";
const std::string kAsk =
    "class Ask {\n  fun kit(): Kot = Kot()\n  fun go(u: Use) { u.held().read() }\n}\n";
const std::string kCompanions = "class Use {\n  companion object { fun kit(): Kit = Kit() }\n"
                                "  class In {\n    companion object { fun kit(): Kot = Kot() }\n"
                                "    fun own() { val k = kit(); k.read() }\n  }\n"
                                "  fun held() = kit()\n"
                                "  fun own() { val k = kit(); k.read() }\n}\n";

EdgeCase kotlin(const char* what, const std::string& use, const std::string& from,
                const std::string& to, const char* expected) {
    return {what, {{"use.kt", kTypes + use}}, "use.kt:" + from, "use.kt:" + to, expected};
}

const Files kImported{
    {"kits.kt", "package kits\n" + kTypes + "fun kit(a: Int): Kit = Kit()\n"},
    {"use.kt",
     "package use\nimport kits.kit\nimport kits.Kot\nclass Use { fun held() = kit(1) }\n" + kAsk}};
const Files kSwift{{"Package.swift", "let package = Package(name: \"Shop\")\n"},
                   {"Sources/Shop/kits.swift", "class Kit { func read() -> Int { return 1 } }\n"
                                               "class Kot { func read() -> Int { return 1 } }\n"
                                               "func kit(_ a: Int) -> Kit { return Kit() }\n"},
                   {"Sources/Shop/use.swift", "class Use { let held = kit(1) }\nclass Ask {\n"
                                              "  func kit() -> Kot { return Kot() }\n"
                                              "  func go(u: Use) { u.held.read() }\n}\n"}};
const Files kPython{{"kits.py", "class Kit:\n    def read(self): return 1\n\n"
                                "class Kot:\n    def read(self): return 1\n\n"
                                "def kit(a) -> Kit: return Kit()\n"},
                    {"use.py", "from kits import kit, Kot\n\nclass Use:\n"
                               "    def held(self): return kit(1)\n\n"
                               "def go(u: Use):\n    def kit() -> Kot: return Kot()\n    kit()\n"
                               "    u.held().read()\n\n"
                               "def other(u: Use):\n    u.held().read()\n"}};

class WhoseFunction : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(WhoseFunction, IsTheOneThatWasCalled) {
    EXPECT_EQ(ulsp::analysis::test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    InEach, WhoseFunction,
    ::testing::Values(
        kotlin("Kotlin, several of a class, in one with its own", kSeveral + kAsk, "Ask.go",
               "Kot.read", "candidate"),
        kotlin("Kotlin, several of a class, in that class", kSeveral + kAsk, "Use.own", "Kit.read",
               "certain"),
        EdgeCase{"Kotlin, another file's, in a class with its own", kImported, "use.kt:Ask.go",
                 "kits.kt:Kot.read", "candidate"},
        kotlin("Kotlin, a companion's, in a class with its own", kCompanions + kAsk, "Ask.go",
               "Kot.read", "candidate"),
        kotlin("Kotlin, a companion's, in its class", kCompanions, "Use.own", "Kit.read",
               "certain"),
        kotlin("Kotlin, that of a class in it", kCompanions, "Use.In.own", "Kot.read", "certain"),
        EdgeCase{"Swift, another file's, in a class with its own", kSwift,
                 "Sources/Shop/use.swift:Ask.go", "Sources/Shop/kits.swift:Kot.read", "candidate"},
        EdgeCase{"Python, another file's, in a function with its own", kPython, "use.py:go",
                 "kits.py:Kot.read", "candidate"},
        EdgeCase{"Python, in one without", kPython, "use.py:other", "kits.py:Kit.read",
                 "certain"}));

} // namespace
