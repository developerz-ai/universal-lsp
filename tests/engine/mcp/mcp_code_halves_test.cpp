// C and C++: a function that two programs or two platforms each have is joined to no declaration
// of it. A rename wrote the header and who calls it, and left the code, or the code alone.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using Files = std::map<std::string, std::string>;

/// `@@` in a file is the name where the rename writes it, whichever of `handles` it is asked of; a
/// `cut` that is written out stays.
struct Renamed {
    std::string test;
    std::vector<std::string> handles;
    Files files;

    static std::string with(std::string text, const std::string& name) {
        for (auto at = text.find("@@"); at != std::string::npos; at = text.find("@@", at)) {
            text.replace(at, 2, name);
        }
        return text;
    }
};

std::ostream& operator<<(std::ostream& out, const Renamed& c) {
    return out << c.test;
}

const std::vector<Renamed>& cases() {
    static const std::vector<Renamed> kCases{
        {"EachProgramHasItsOwn",
         {"a/till.h:cut", "a/till.c:cut"},
         {{"a/till.h", "int @@(int n);\n"},
          {"a/till.c", "#include \"till.h\"\nint @@(int n) { return n; }\n"},
          {"a/main.c", "#include \"till.h\"\nint main(void) { return @@(3); }\n"},
          {"b/till.h", "int cut(int n);\n"},
          {"b/till.c", "#include \"till.h\"\nint cut(int n) { return n + 1; }\n"},
          {"b/main.c", "#include \"till.h\"\nint main(void) { return cut(4); }\n"}}},
        {"TwoPlatformsShareAHeader",
         {"till.h:cut", "unix.c:cut", "windows.c:cut"},
         {{"till.h", "int @@(int n);\n"},
          {"unix.c", "#include \"till.h\"\nint @@(int n) { return n; }\n"},
          {"windows.c", "#include \"till.h\"\nint @@(int n) { return n ? @@(0) : 1; }\n"},
          {"main.c", "#include \"till.h\"\nint main(void) { return @@(3); }\n"}}},
        {"AHeaderThatSaysNoParameters",
         {"till.h:cut", "unix.c:cut", "windows.c:cut"},
         {{"till.h", "int @@();\n"},
          {"unix.c", "#include \"till.h\"\nint @@(int n) { return n; }\n"},
          {"windows.c", "#include \"till.h\"\nint @@(int n) { return n + 1; }\n"},
          {"main.c", "#include \"till.h\"\nint main(void) { return @@(3); }\n"}}},
        // The header is read as C.
        {"ThatHeaderWithCodeOfCpp",
         {"till.h:cut", "unix.cpp:cut", "windows.cpp:cut"},
         {{"till.h", "int @@();\n"},
          {"unix.cpp", "#include \"till.h\"\nint @@() { return 1; }\n"},
          {"windows.cpp", "#include \"till.h\"\nint @@() { return 2; }\n"},
          {"main.cpp", "#include \"till.h\"\nint main() { return @@(); }\n"}}},
        {"ThroughAnotherHeader",
         {"till.h:cut", "one.c:cut"},
         {{"till.h", "int @@(int n);\n"},
          {"all.h", "#include \"till.h\"\n"},
          {"one.c", "#include \"all.h\"\nint @@(int n) { return n; }\n"},
          {"two.c", "#include \"all.h\"\nint @@(int n) { return n + 1; }\n"}}},
        {"Methods",
         {"a/till.hpp:Till::cut", "a/till.cpp:Till::cut"},
         {{"a/till.hpp", "struct Till { int @@(int n) const; };\n"},
          {"a/till.cpp", "#include \"till.hpp\"\nint Till::@@(int n) const { return n; }\n"},
          {"a/main.cpp", "#include \"till.hpp\"\nint main() { Till t; return t.@@(3); }\n"},
          {"b/till.hpp", "struct Till { int cut(int n) const; };\n"},
          {"b/till.cpp", "#include \"till.hpp\"\nint Till::cut(int n) const { return 1; }\n"},
          {"b/main.cpp", "#include \"till.hpp\"\nint main() { Till t; return t.cut(4); }\n"}}},
        {"Variables",
         {"till.h:cut", "one.c:cut"},
         {{"till.h", "extern int @@;\n"},
          {"one.c", "#include \"till.h\"\nint @@ = 1;\n"},
          {"two.c", "#include \"till.h\"\nint @@ = 2;\n"},
          {"use.c", "#include \"till.h\"\nint use(void) { return @@; }\n"}}},
        // What `static` or no include keeps apart is another function.
        {"AStaticOne",
         {"till.h:cut", "one.c:cut"},
         {{"till.h", "int @@(int n);\n"},
          {"one.c", "#include \"till.h\"\nint @@(int n) { return n; }\n"},
          {"two.c", "static int cut(int n) { return n + 1; }\nint two(void) { return cut(1); }\n"},
          {"three.c", "int cut(int n) { return n + 2; }\n"}}},
    };
    return kCases;
}

/// Each case once for each place that it is asked at.
std::vector<Renamed> asked_everywhere() {
    std::vector<Renamed> out;
    for (const Renamed& each : cases()) {
        for (std::size_t i = 0; i < each.handles.size(); ++i) {
            out.push_back({each.test + std::to_string(i), {each.handles[i]}, each.files});
        }
    }
    return out;
}

class EngineMcpCodeHalves : public ulsp::test::McpFixture,
                            public ::testing::WithParamInterface<Renamed> {};

class EngineMcpOpenDeclaration : public ulsp::test::McpFixture {};

TEST_P(EngineMcpCodeHalves, AreRenamedTogether) {
    const Renamed& c = GetParam();
    for (const auto& [path, text] : c.files) {
        spit(repo() / path, Renamed::with(text, "cut"));
    }
    start();
    const auto ask = R"({"handle":")" + c.handles.front() + R"(","new_name":"trim")";
    const auto told = call("rename", ask + "}").text;
    EXPECT_NE(told.find("renamed with it, one declares or calls the other by its name ("),
              std::string::npos)
        << told;
    const auto done = call("rename", ask + R"(,"apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    for (const auto& [path, text] : c.files) {
        EXPECT_EQ(slurp(repo() / path), Renamed::with(text, "trim")) << path << "\n" << done;
    }
}

// `int cut();` of C has the one body of the workspace for its own, whatever that takes.
TEST_F(EngineMcpOpenDeclaration, IsRenamedWithItsOneBody) {
    const Files files{
        {"till.h", "int @@();\n"},
        {"till.c", "#include \"till.h\"\nint @@(int n) { return n; }\n"},
        {"main.c", "#include \"till.h\"\nint main(void) { return @@(3); }\n"},
        {"far.c", "extern int @@();\nint far(void) { return @@(4); }\n"},
        {"own.c", "static int cut() { return 1; }\nint own(void) { return cut(); }\n"}};
    for (const auto& [path, text] : files) {
        spit(repo() / path, Renamed::with(text, "cut"));
    }
    start();
    for (const std::string path : {"till.h", "till.c", "far.c"}) {
        const auto told =
            call("rename", R"({"handle":")" + path + R"(:cut","new_name":"trim"})").text;
        EXPECT_NE(told.find(": 5 edits in 4 files planned"), std::string::npos) << told;
    }
    const auto done = call("rename", R"({"handle":"till.c:cut","new_name":"trim","apply":true})");
    EXPECT_TRUE(done.text.starts_with("status: applied\n")) << done.text;
    for (const auto& [path, text] : files) {
        EXPECT_EQ(slurp(repo() / path), Renamed::with(text, "trim")) << path << "\n" << done.text;
    }
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpCodeHalves, ::testing::ValuesIn(asked_everywhere()),
                         [](const auto& made) { return made.param.test; });

} // namespace
