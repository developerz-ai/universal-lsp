#include "engine/index/trace.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::parse_trace;
using indexer::TraceFrame;

std::vector<std::string> frames(std::string_view text) {
    std::vector<std::string> out;
    for (const TraceFrame& f : parse_trace(text)) {
        out.push_back(f.path + ":" + std::to_string(f.line) + "@" + std::to_string(f.trace_line));
    }
    return out;
}

TEST(EngineTraceParse, ReadsEveryCommonFrameShape) {
    EXPECT_EQ(frames("Traceback (most recent call last):\n"
                     "  File \"/srv/app/pkg/store.py\", line 3, in get\n"
                     "    return key\n"
                     "KeyError: 'k'\n"),
              std::vector<std::string>{"/srv/app/pkg/store.py:3@2"});
    EXPECT_EQ(frames("Exception in thread \"main\" java.lang.NullPointerException\n"
                     "\tat com.x.Store.get(Store.java:12)\n"
                     "\tat com.x.Main.main(Main.java:5)\n"
                     "\tat java.base/jdk.internal.Native.invoke(Native Method)\n"),
              (std::vector<std::string>{"Store.java:12@2", "Main.java:5@3"}));
    EXPECT_EQ(frames("TypeError: x is undefined\n"
                     "    at parseConfig (/ci/repo/src/config.ts:3:10)\n"
                     "    at file:///ci/repo/src/main.ts:5:18\n"
                     "    at node:internal/main:1:1\n"),
              (std::vector<std::string>{"/ci/repo/src/config.ts:3@2", "/ci/repo/src/main.ts:5@3"}));
    EXPECT_EQ(frames("goroutine 1 [running]:\n"
                     "main.greet(...)\n"
                     "\t/go/src/app/go/main.go:4 +0x1d\n"),
              std::vector<std::string>{"/go/src/app/go/main.go:4@3"});
    EXPECT_EQ(frames("thread 'main' panicked at src/lib.rs:7:5:\n"
                     "   3: app::run\n"
                     "             at ./src/lib.rs:7:5\n"),
              (std::vector<std::string>{"src/lib.rs:7@1", "./src/lib.rs:7@3"}));
    EXPECT_EQ(frames("    #3 0x55d4 in Store::get(int) /b/src/store.cc:41:7\n"),
              std::vector<std::string>{"/b/src/store.cc:41@1"});
    // The path begins where it does, whatever stands before it.
    EXPECT_EQ(frames("#4  0x000055 in till_open (n=1) at src/till.c:12\n"
                     "#10 0x000055 in main (argc=1, argv=0x7f) at my lib/main.c:3\n"
                     "#1  till_open (name=0x55 \"a:b\") at till.c:4\n"
                     "#5 /a/till.php(12): Till->open()\n"),
              (std::vector<std::string>{"src/till.c:12@1", "my lib/main.c:3@2", "till.c:4@3",
                                        "/a/till.php:12@4"}));
}

// The function that each frame says it is in, as the source has it.
TEST(EngineTraceParse, AFrameNamesItsFunction) {
    const auto said = [](std::string_view text) {
        std::string out;
        for (const TraceFrame& f : parse_trace(text)) {
            out += (out.empty() ? "" : " ") + (f.function.empty() ? "-" : f.function);
        }
        return out;
    };
    EXPECT_EQ(said("  File \"/a/till.py\", line 3, in open\r\n    code\n"
                   "  File \"/a/till.py\", line 4, in <module>\n"
                   "  File \"/a/till.py\", line 5, in <lambda>\n"
                   "  File \"/a/till.py\", line 6\n"
                   "app/till.py:8: in größe\napp/till.py:8: ValueError\n"),
              "open - - - größe -");
    EXPECT_EQ(said("    at open (/a/till.ts:3:1)\n    at Desk.open (/a/till.ts:3:1)\n"
                   "    at Desk.#open [as run] (/a/till.ts:3:1)\n"
                   "    at async Desk.open (/a/till.ts:3:1)\n    at new Till (/a/till.ts:3:1)\n"
                   "    at Object.<anonymous> (/a/till.ts:3:1)\n    at /a/till.ts:3:1\n"
                   "    at eval (eval at open (/a/till.js:3:1), <anonymous>:1:1)\n"),
              "open open #open open Till - - -");
    EXPECT_EQ(
        said("\tat shop.Till.open(Till.java:12)\n\tat shop.Till$Desk.open(Till.java:12)\n"
             "\tat shop.Till.<init>(Till.java:12)\n\tat shop.Till.lambda$open$0(Till.java:12)\n"
             "\tat shop.Till.access$000(Till.java:12)\n\tat shop.TillKt.open(Till.kt:12)\n"
             "\tat shop.Till.getTotal(Till.kt:12)\n\tat shop.TillKt$open$1.invoke(Till.kt:12)\n"),
        "open open - open - open - -");
    // A source may have an `invoke` too: only a class that is made for a lambda has no name for it.
    EXPECT_EQ(said("\tat shop.Till.invoke(Till.java:12)\n\tat shop.Till$1.invoke(Till.java:12)\n"
                   "\tat shop.Till.invoke(Till.kt:12)\n"
                   "\tat shop.TillKt$open$1.invokeSuspend(Till.kt:12)\n"),
              "invoke invoke invoke -");
    EXPECT_EQ(said("   at Shop.Till.Open(Int32 n) in /a/Till.cs:line 12\n"
                   "   at Shop.Till.get_Total() in /a/Till.cs:line 12\n"
                   "   at Shop.Till..ctor() in /a/Till.cs:line 12\n"
                   "   at Shop.Till.<OpenAsync>d__3.MoveNext() in /a/Till.cs:line 12\n"),
              "Open Total - -");
    EXPECT_EQ(said("shop/till.Open(...)\n\t/a/till.go:4 +0x1d\n"
                   "shop/till.(*Desk).Open(0xc000, {0x1, 0x2})\n\t/a/till.go:4 +0x1d\n"
                   "shop/till.Open.func1.2()\n\t/a/till.go:4 +0x1d\n"
                   "shop/till.Map[...](0x1)\n\t/a/till.go:4 +0x1d\n"
                   "created by shop/till.Open in goroutine 1\n\t/a/till.go:4 +0x1d\n"),
              "Open Open Open Map Open");
    EXPECT_EQ(said("   3: shop::till::open\n             at ./src/till.rs:4:5\n"
                   "   4: shop::Till::open::{{closure}}::h0123456789abcdef\n"
                   "             at ./src/till.rs:4:5\n"
                   "thread 'main' panicked at src/till.rs:7:5:\n"),
              "open open -");
    EXPECT_EQ(said("    #1 0x55d4 in shop::Till::open(int) /a/till.cc:41:7\n"
                   "    #2 0x55d4 in till_open /a/till.c:41:7\n"
                   "    #3 0x55d4 in void shop::map<int>(int) /a/till.cc:41:7\n"
                   "#4  0x000055 in till_open (n=1) at src/till.c:12\n"
                   "#5 /a/till.php(12): Till->open()\n"
                   "    #6 0x55d4 in shop::Till::~Till() /a/till.cc:41:7\n"),
              "open till_open - till_open - ~Till")
        << "PHP says what is called there";
    // The folders are called as they like, and so is a function.
    EXPECT_EQ(said("    #1 0x55 in shop::open(int) /src/operator/till.cc:4\n"
                   "    #2 0x55 in till_open /src/operator/till.c:4\n"
                   "    #3 0x55 in shop::operator_count(int) /a/till.cc:4\n"
                   "    #4 0x55 in shop::Till::operator()(int) /a/till.cc:4\n"
                   "    #5 0x55 in operator new(unsigned long) /a/till.cc:4\n"
                   "#6  0x55 in till_open (n=1) at operator/till.c:4\n"
                   "#7  till_open (n=1) at operator/till.c:4\n"
                   "#10 0x55 in till_open (n=1) at operator/till.c:4\n"),
              "open till_open operator_count - - till_open till_open till_open");
    EXPECT_EQ(said("app/till.rb:3:in 'Shop::Till#open'\n\tfrom app/till.rb:3:in `block in open'\n"
                   "app/till.rb:3:in `<main>'\nlib/till.lua:3: in function 'open'\n"
                   "lib/till.lua:3: in upvalue 'cb'\nlib/till.lua:3: in main chunk\n"
                   "    (shop 0.1.0) lib/till.ex:4: Shop.Till.open/1\n"
                   "    (shop 0.1.0) lib/till.ex:4: anonymous fn/1 in Shop.Till.open/2\n"),
              "open open - open - - open open");
}

TEST(EngineTraceParse, LineEndingsAndEdgesOfTheText) {
    EXPECT_EQ(frames("a.py:1\r\nb.py:2\r\n"), (std::vector<std::string>{"a.py:1@1", "b.py:2@2"}));
    EXPECT_EQ(frames("a.py:1"), std::vector<std::string>{"a.py:1@1"}) << "no final newline";
    EXPECT_TRUE(frames("").empty());
    EXPECT_TRUE(frames("\n\n").empty());
    EXPECT_EQ(frames("C:\\work\\app\\main.py:9\n"),
              std::vector<std::string>{"C:\\work\\app\\main.py:9@1"});
    EXPECT_EQ(frames("my lib/store.ts:1:3: error: boom\n"),
              std::vector<std::string>{"my lib/store.ts:1@1"});
    EXPECT_EQ(frames("src/ü/日本.ts:2:1 🙂\n"), std::vector<std::string>{"src/ü/日本.ts:2@1"});
}

TEST(EngineTraceParse, KeepsCompletePathsWithLocationDecorations) {
    EXPECT_EQ(frames("src/app/(auth)/page.ts:3:10: error\n"
                     "  --> my lib/main.rs:5:6\n"
                     "  #3 0x55d4 in Store::get(int) /work/my repo/src/store.cc:41:7\n"),
              (std::vector<std::string>{"src/app/(auth)/page.ts:3@1", "my lib/main.rs:5@2",
                                        "/work/my repo/src/store.cc:41@3"}));
    const auto js = parse_trace("  at run (file:///repo/main.mjs?v=2:3:10)\n"
                                "  at file:///repo/a%23b.js?q=x:12#run:5:17\n");
    ASSERT_EQ(js.size(), 2U);
    EXPECT_EQ(js[0].path, "/repo/main.mjs");
    EXPECT_EQ(js[1].path, "/repo/a#b.js");
    EXPECT_EQ(js[1].line, 5U);
    EXPECT_EQ(js[1].column, 17U);
}

TEST(EngineTraceParse, ParenthesizedLocationsExcludeTheirDiagnosticPrefix) {
    const auto parsed = parse_trace("error (src/main.ts:5:18)\n"
                                    "error (my repo/(auth)/main.ts:6:21)\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "src/main.ts");
    EXPECT_EQ(parsed[0].column, 18U);
    EXPECT_EQ(parsed[1].path, "my repo/(auth)/main.ts");
    EXPECT_EQ(parsed[1].column, 21U);
}

TEST(EngineTraceParse, CompilerAndAsanKeepBracketsInDirectoryNames) {
    const auto parsed = parse_trace("src/app/[id]/page.ts:3:10: error\n"
                                    "  #0 0x123 in main /repo/[test]/main.cc:7:4\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "src/app/[id]/page.ts");
    EXPECT_EQ(parsed[0].column, 10U);
    EXPECT_EQ(parsed[1].path, "/repo/[test]/main.cc");
    EXPECT_EQ(parsed[1].column, 4U);
}

TEST(EngineTraceParse, V8EvalUsesTheRealNestedSourceLocation) {
    const auto parsed =
        parse_trace("  at eval (eval at run (/repo/src/main.js:5:3), <anonymous>:1:1)\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "/repo/src/main.js");
    EXPECT_EQ(parsed[0].line, 5U);
    EXPECT_EQ(parsed[0].column, 3U);
    EXPECT_TRUE(parsed[0].v8_column);
}

TEST(EngineTraceParse, RustBacktracePreservesSpacesAndNonV8Columns) {
    const auto parsed = parse_trace("      at ./my repo/src/lib.rs:7:5\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "./my repo/src/lib.rs");
    EXPECT_EQ(parsed[0].line, 7U);
    EXPECT_EQ(parsed[0].column, 5U);
    EXPECT_FALSE(parsed[0].v8_column);
}

TEST(EngineTraceParse, PanicAndRelativeAsanLocationsPreservePaths) {
    const auto parsed = parse_trace("thread 'main' panicked at my repo/src/lib.rs:7:5:\n"
                                    "  #0 0x123 in main src/app.cc:7:4\n"
                                    "  #1 0x123 in main ./my repo/src/main.cc:8:6\n");
    ASSERT_EQ(parsed.size(), 3U);
    EXPECT_EQ(parsed[0].path, "my repo/src/lib.rs");
    EXPECT_EQ(parsed[0].column, 5U);
    EXPECT_EQ(parsed[1].path, "src/app.cc");
    EXPECT_EQ(parsed[1].column, 4U);
    EXPECT_EQ(parsed[2].path, "./my repo/src/main.cc");
    EXPECT_EQ(parsed[2].column, 6U);
}

TEST(EngineTraceParse, RustPanicWithThreadIdKeepsTheWholePath) {
    EXPECT_EQ(frames("thread 'main' (1234) panicked at my repo/src/lib.rs:7:5:\n"),
              std::vector<std::string>{"my repo/src/lib.rs:7@1"});
}

TEST(EngineTraceParse, RelativeAsanLocationsFollowTheDemangledSignature) {
    EXPECT_EQ(
        frames("#0 0x123 in Foo::run(unsigned int) src/app.cc:7:4\n"
               "#1 0x123 in operator new(unsigned long) src/app.cc:8:5\n"
               "#2 0x123 in Foo::operator()(int (*)(unsigned int)) const my repo/src/app.cc:9:6\n"),
        (std::vector<std::string>{"src/app.cc:7@1", "src/app.cc:8@2", "my repo/src/app.cc:9@3"}));
}

TEST(EngineTraceParse, FileUrlAcceptsZeroColumnWithoutAcceptingZeroLine) {
    const auto parsed = parse_trace("  at file:///repo/main.js:5:0\n"
                                    "  at file:///repo/main.js:0\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "/repo/main.js");
    EXPECT_EQ(parsed[0].line, 5U);
    EXPECT_EQ(parsed[0].column, 0U);
    EXPECT_TRUE(parsed[0].v8_column);
}

TEST(EngineTraceParse, FileUrlUsesTrailingLineAndColumnAfterQueryFields) {
    const auto parsed = parse_trace("  at file:///repo/main.js?version=1:2:3:17:19\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "/repo/main.js");
    EXPECT_EQ(parsed[0].line, 17U);
    EXPECT_EQ(parsed[0].column, 19U);
}

TEST(EngineTraceParse, CompilerPrefersThePrimaryLocationToItsNote) {
    const auto parsed = parse_trace("src/a.cpp:3:10: note: see declaration (src/b.hpp:5)\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "src/a.cpp");
    EXPECT_EQ(parsed[0].line, 3U);
    EXPECT_EQ(parsed[0].column, 10U);
}

TEST(EngineTraceParse, CompilerCoordinatesKeepApostrophes) {
    const auto parsed = parse_trace("my team's repo/src/main.cpp:7:4: error: bad token\n");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "my team's repo/src/main.cpp");
    EXPECT_EQ(parsed[0].line, 7U);
    EXPECT_EQ(parsed[0].column, 4U);
}

TEST(EngineTraceParse, MsvcCompilerCoordinatesPreserveTheLineAndColumn) {
    const auto parsed = parse_trace("C:\\src\\main.cpp(7,4): error C2143: syntax error\n"
                                    "src/my repo/(build)/main.cpp(12) : warning C4996\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "C:\\src\\main.cpp");
    EXPECT_EQ(parsed[0].line, 7U);
    EXPECT_EQ(parsed[0].column, 4U);
    EXPECT_EQ(parsed[1].path, "src/my repo/(build)/main.cpp");
    EXPECT_EQ(parsed[1].line, 12U);
    EXPECT_EQ(parsed[1].column, 0U);
}

TEST(EngineTraceParse, MsvcCompilerCoordinatesIgnoreMsbuildProjectPrefixes) {
    const auto parsed = parse_trace("1>C:\\src\\main.cpp(7,4): error C2143\n"
                                    "  12> src/my repo/main.cpp(8) : warning C4996\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "C:\\src\\main.cpp");
    EXPECT_EQ(parsed[0].line, 7U);
    EXPECT_EQ(parsed[0].column, 4U);
    EXPECT_EQ(parsed[1].path, "src/my repo/main.cpp");
    EXPECT_EQ(parsed[1].line, 8U);
}

TEST(EngineTraceParse, UnindentedPythonExceptionContinuationIsNotAFrame) {
    EXPECT_EQ(frames("Traceback (most recent call last):\n"
                     "  File \"my repo/app.py\", line 5, in load\n"
                     "ValueError: expected\n"
                     "File \"config.py\", line 10\n"),
              std::vector<std::string>{"my repo/app.py:5@2"});
}

TEST(EngineTraceParse, PythonExceptionMessageCannotCreateATracebackFrame) {
    EXPECT_EQ(frames("  |   File \"my repo/app.py\", line 5, in load\n"
                     "ValueError: expected File \"config.py\", line 10\n"),
              std::vector<std::string>{"my repo/app.py:5@1"});
}

TEST(EngineTraceParse, AsanHandlesReturnsAndDivisionOperators) {
    EXPECT_EQ(frames("#0 0x123 in void run<int>(unsigned int) my repo/src/app.cc:7:4\n"
                     "#1 0x123 in Foo::operator/(unsigned int) my repo/src/main.cc:8:4\n"
                     "#2 0x123 in int run(unsigned int) my repo/src/app.cc:9:4\n"),
              (std::vector<std::string>{"my repo/src/app.cc:7@1", "my repo/src/main.cc:8@2",
                                        "my repo/src/app.cc:9@3"}));
}

TEST(EngineTraceParse, LocalhostFileUrlKeepsTheLocalPath) {
#if defined(_WIN32)
    constexpr std::string_view local = "C:/my repo/app.js";
#else
    constexpr std::string_view local = "/C:/my repo/app.js";
#endif
    const auto parsed = parse_trace("  at file://localhost/C:/my%20repo/app.js:5:3\n"
                                    "  at file://LOCALHOST/C:/my%20repo/app.js:6:4\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, local);
    EXPECT_EQ(parsed[0].line, 5U);
    EXPECT_EQ(parsed[0].column, 3U);
    EXPECT_EQ(parsed[1].path, local);
    EXPECT_EQ(parsed[1].line, 6U);
    EXPECT_EQ(parsed[1].column, 4U);
}

#if defined(_WIN32)
TEST(EngineTraceParse, WindowsFileUrlKeepsItsUncAuthority) {
    const auto parsed = parse_trace("  at file://server/share/app.js:5:3\n"
                                    "  at file:///C:/repo/my%20app.js:6:4\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "//server/share/app.js");
    EXPECT_EQ(parsed[0].line, 5U);
    EXPECT_EQ(parsed[0].column, 3U);
    EXPECT_TRUE(parsed[0].v8_column);
    EXPECT_EQ(parsed[1].path, "C:/repo/my app.js");
}
#endif

TEST(EngineTraceParse, LongNumericLogLineDoesNotDelayTheNextFrame) {
    std::string input = "counter";
    for (int i = 0; i < 400'000; ++i) {
        input += ":1";
    }
    input += "\nsrc/log.cpp:8:2";
    EXPECT_EQ(frames(input), std::vector<std::string>{"src/log.cpp:8@2"});
}

TEST(EngineTraceParse, LongAsanLineWithoutLocation) {
    std::string input = "#0 0x123 in example";
    for (int i = 0; i < 400'000; ++i) {
        input += " /dir";
    }
    EXPECT_TRUE(parse_trace(input).empty());
    input += " diagnostic: /valid/source.cc:41:7";
    const auto parsed = parse_trace(input);
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].path, "/valid/source.cc");
    EXPECT_EQ(parsed[0].column, 7U);
}

TEST(EngineTraceParse, SkipsWhatIsNotAFrame) {
    EXPECT_TRUE(frames("listening on localhost:8080\n").empty()) << "no file extension";
    EXPECT_TRUE(frames("GET https://example.com:443/a.js:1\n").empty()) << "a URL";
    EXPECT_TRUE(frames("a.py:0\n").empty()) << "lines are 1-based";
    EXPECT_TRUE(frames("a.py:99999999999999999999\n").empty()) << "overflow";
    EXPECT_TRUE(frames("12:30:01 ready\n").empty());
}

TEST(EngineTraceParse, DotNetFramesKeepTheFullPathAndLine) {
    const auto frames = parse_trace("   at App.Main() in /repo/my app/Program.cs:line 12\r\n"
                                    "   at A.B() in C:\\src\\Other.cs:line 23\n");
    ASSERT_EQ(frames.size(), 2U);
    EXPECT_EQ(frames[0].path, "/repo/my app/Program.cs");
    EXPECT_EQ(frames[0].line, 12U);
    EXPECT_EQ(frames[0].column, 0U);
    EXPECT_FALSE(frames[0].v8_column);
    EXPECT_EQ(frames[1].path, "C:\\src\\Other.cs");
    EXPECT_EQ(frames[1].line, 23U);
}

} // namespace
} // namespace ulsp::test
