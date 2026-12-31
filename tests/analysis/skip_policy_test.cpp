#include "analysis/extract/skip_policy.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using ulsp::analysis::extract::classify;
using ulsp::analysis::extract::SkipPolicy;
using ulsp::analysis::extract::SkipReason;

TEST(SkipPolicy, ParsesOrdinarySource) {
    EXPECT_EQ(classify("def f():\n    return 1\n"), SkipReason::none);
    EXPECT_EQ(classify(""), SkipReason::none);
}

TEST(SkipPolicy, SkipsOverFourMebibytes) {
    EXPECT_EQ(classify(std::string(std::size_t{4} << 20, '\n')), SkipReason::none);
    EXPECT_EQ(classify(std::string((std::size_t{4} << 20) + 1, '\n')), SkipReason::too_large);
}

/// `count` definitions as a minifier writes them, in one line.
std::string packed(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += "function f" + std::to_string(i) + "(a,b){if(a){return g(b)};h(a)}";
    }
    return out;
}

std::string repeated(std::string_view text, int times) {
    std::string out;
    for (int i = 0; i < times; ++i) {
        out += text;
    }
    return out;
}

TEST(SkipPolicy, AFileThatIsOneLongLineIsMinified) {
    EXPECT_EQ(classify(packed(200)), SkipReason::minified);
    EXPECT_EQ(classify(packed(200) + "\n//# sourceMappingURL=app.js.map\n"), SkipReason::minified);
    const std::string license = "/*!\n * app v1.0.0\n * (c) its authors\n * MIT\n */\n";
    EXPECT_EQ(classify(license + packed(200)), SkipReason::minified) << "a comment is no code";
    EXPECT_EQ(classify("x = \"" + repeated("data ", 2000) + "\""), SkipReason::minified);
}

// An inline picture, a table on one line, a paragraph of a document: the rest is source.
TEST(SkipPolicy, ASourceWithALongLineIsParsed) {
    const std::string source = "import x from 'x';\n\nexport function Logo() {\n  return (\n";
    const std::string end = "  );\n}\n";
    const std::string picture = "    <path d=\"" + repeated("M12.5 3.25 4 1", 1200) + "\" />\n";
    EXPECT_EQ(classify(source + picture + end), SkipReason::none);
    const std::string table = "const all = [" + repeated("{ name: 'a', of: 1 }, ", 1000) + "];\n";
    EXPECT_EQ(classify(source + table + end), SkipReason::none);
    const std::string words = repeated("What a sentence says of the file. ", 40) + "\n\n";
    EXPECT_EQ(classify("# Title\n\n" + repeated(words, 20)), SkipReason::none);
    // However short the rest of it is.
    EXPECT_EQ(classify("a = 1\nb = 2\nc = 3\nd = \"" + repeated("data ", 9000) + "\"\n"),
              SkipReason::none);
}

// A key, a picture or a text that is cut into lines: what declares it is all that somebody typed.
TEST(SkipPolicy, ALongTextOnLinesOfItsOwnIsParsed) {
    const std::string key = "    \"" + repeated("MIIEpAIB", 75) + "\"\n";
    EXPECT_EQ(classify("static const char key[] =\n" + repeated(key, 8) + ";\n"), SkipReason::none);
    const std::string words = "    \"" + repeated("void main() { a = b; } ", 26) + "\"\n";
    EXPECT_EQ(classify("const char* shader =\n" + repeated(words, 8) + ";\n"), SkipReason::none);
}

// The braces around the rows of a table end no statement.
TEST(SkipPolicy, ATableOfNumbersWithoutSpacesIsParsed) {
    const std::string rows = repeated("{1,2},", 80) + "\n";
    EXPECT_EQ(classify("const int pairs[][2] = {\n" + repeated(rows, 40) + "};\n"),
              SkipReason::none);
    EXPECT_EQ(classify("const int one = 1;\nconst int two = 2;\nconst int pairs[][2] = {\n" +
                       repeated(rows, 40) + "};\n"),
              SkipReason::none);
}

// A minifier may end its lines at 500 bytes.
TEST(SkipPolicy, ABundleOnLinesOfOneLengthIsMinified) {
    EXPECT_EQ(classify(repeated(packed(12) + "\n", 10)), SkipReason::minified);
}

// Of a bundle some lines are short: a library's banner, a template, a stylesheet in a string.
TEST(SkipPolicy, ABundleWithShortLinesIsMinified) {
    const std::string some = repeated("  margin: 0;\n", 60);
    EXPECT_EQ(classify(packed(500) + "\n" + some + packed(500)), SkipReason::minified);
    EXPECT_EQ(classify(repeated(packed(60) + "\n", 20) + some), SkipReason::minified);
}

// A comment is no code, however it is drawn, and hides none that stands behind it.
TEST(SkipPolicy, TheTextOfACommentIsNoPackedCode) {
    const std::string source = "const a = 1;\nconst b = 2;\nconst c = 3;\n";
    const std::string marks = repeated(";", 500);
    EXPECT_EQ(classify(source + repeated("//" + marks + "\n", 40)), SkipReason::none);
    EXPECT_EQ(classify(source + repeated("// */" + marks + "\n", 40)), SkipReason::none);
    EXPECT_EQ(classify(source + "/*\n" + repeated(marks + "\n", 40) + "*/\n"), SkipReason::none);
    EXPECT_EQ(classify(source + repeated("/* a */ /*" + marks + "*/\n", 40)), SkipReason::none);
    EXPECT_EQ(classify(source + repeated("/* app */" + packed(60) + "\n", 20)),
              SkipReason::minified);
}

// What is typed on one line is read: it costs nothing, and its names are asked for.
TEST(SkipPolicy, ASmallFileIsParsedWhateverItsLines) {
    EXPECT_EQ(classify(packed(60)), SkipReason::none);
    EXPECT_EQ(classify("__all__ = [" + repeated("'name', ", 100) + "]\n"), SkipReason::none);
}

TEST(SkipPolicy, LongLinesOfOrdinarySourceAreParsed) {
    const std::string line =
        "    self.assertEqual(sorted(found), [" + repeated("'a', ", 60) + "])\n";
    EXPECT_EQ(classify(repeated(line, 300)), SkipReason::none);
}

TEST(SkipPolicy, NulByteMeansBinary) {
    using namespace std::string_literals;
    EXPECT_EQ(classify("ELF\0\1\2"s), SkipReason::binary);
}

TEST(SkipPolicy, TheLargestSizeIsConfigurable) {
    EXPECT_EQ(classify("abcdef", SkipPolicy{.max_bytes = 3}), SkipReason::too_large);
}

} // namespace
