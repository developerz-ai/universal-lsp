// The TOML reader Cargo.toml is read with (resolve/toml.hpp).
#include "../../analysis/src/resolve/toml.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis::resolve;

/// The document as `path = value` lines, tables walked in order.
void lines(const TomlValue& value, const std::string& path, std::string& out) {
    switch (value.kind) {
    case TomlValue::Kind::table:
        for (std::size_t i = 0; i < value.keys.size(); ++i) {
            lines(value.items[i], path.empty() ? value.keys[i] : path + "/" + value.keys[i], out);
        }
        if (value.keys.empty()) {
            out += path + " = {}\n";
        }
        return;
    case TomlValue::Kind::array:
        for (std::size_t i = 0; i < value.items.size(); ++i) {
            lines(value.items[i], path + "[" + std::to_string(i) + "]", out);
        }
        return;
    case TomlValue::Kind::string:
        out += path + " = '" + value.text + "'\n";
        return;
    case TomlValue::Kind::boolean:
        out += path + " = " + (value.truth ? "yes" : "no") + "\n";
        return;
    case TomlValue::Kind::other:
        out += path + " = " + value.text + "\n";
        return;
    }
}

TEST(Toml, ReadsEveryShapeAManifestUses) {
    struct Case {
        std::string text;
        std::string want;
    };

    const std::vector<Case> cases{
        {"a = \"x\" # why\nb = true\nc = 1_000\n", "a = 'x'\nb = yes\nc = 1_000\n"},
        {"[p]\nname='x'\r\n[p.q]\nn=1", "p/name = 'x'\np/q/n = 1\n"},
        {"a.workspace = true\na.\"b c\".d = 2\n", "a/workspace = yes\na/b c/d = 2\n"},
        {"d = { path = \"../x\", features = [\"a\", 'b'], v = { w = 1.5 } }\n",
         "d/path = '../x'\nd/features[0] = 'a'\nd/features[1] = 'b'\nd/v/w = 1.5\n"},
        {"m = [\n  \"a\", # one\n  \"b\",\n]\n", "m[0] = 'a'\nm[1] = 'b'\n"},
        {"[[bin]]\nname = \"a\"\n[[bin]]\nname = \"b\"\n[bin.x]\ny = 1\n",
         "bin[0]/name = 'a'\nbin[1]/name = 'b'\nbin[1]/x/y = 1\n"},
        {"[target.'cfg(unix)'.dependencies]\nlibc = \"0.2\"\n",
         "target/cfg(unix)/dependencies/libc = '0.2'\n"},
        {"[a.b]\nx = 1\n[a]\ny = 2\n", "a/b/x = 1\na/y = 2\n"},
        {"s = \"\"\"\none\n  two \\\n  three\"\"\"\nt = '''\n\\n'''\n",
         "s = 'one\n  two three'\nt = '\\n'\n"},
        {"s = \"a\\tb \\u00e9 \\\"q\\\"\"\n", "s = 'a\tb \xC3\xA9 \"q\"'\n"},
        {"when = 1979-05-27 07:32:00\n", "when = 1979-05-27 07:32:00\n"},
        {"[lints]\n\n[x]\ny = {}\n", "lints = {}\nx/y = {}\n"},
        {"\xEF\xBB\xBF# only a comment", " = {}\n"},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.text);
        const auto document = read_toml(c.text);
        ASSERT_TRUE(document) << document.error().what();
        std::string got;
        lines(document.value(), "", got);
        EXPECT_EQ(got, c.want);
    }
}

TEST(Toml, RefusesWhatItCannotRead) {
    for (const std::string text :
         {"a = \"x", "a = ", "a 1", "[a", "a = 1\na = 2", "a = 1\n[a]\nb = 1", "a = [1 2]",
          "a = { b = 1", "= 1", "a = \"\\q\"", "a = \"\\ud\"", "[[a]]\nb = 1\n[a.b]\nc = 1",
          "a = 1 b = 2"}) {
        SCOPED_TRACE(text);
        const auto document = read_toml(text);
        ASSERT_FALSE(document);
        EXPECT_NE(std::string(document.error().what()).find("line "), std::string::npos);
    }
}

// The reader once stepped over the byte behind the text and counted it in the line it named.
TEST(Toml, ABackslashAtTheEndReadsNothingBehindTheText) {
    for (const std::string text : {"a = \"\\\n", "a = \"x\\\n", "a = \"\"\"x\\\n", "\"\\\n"}) {
        SCOPED_TRACE(text);
        const auto document = read_toml(std::string_view(text).substr(0, text.size() - 1));
        ASSERT_FALSE(document);
        EXPECT_NE(std::string(document.error().what()).find("line 1: a string that does not end"),
                  std::string::npos)
            << document.error().what();
    }
}

TEST(Toml, AHostileDocumentIsRefusedNotRecursed) {
    std::string arrays = "a = ";
    std::string keys = "a";
    for (int i = 0; i < 100'000; ++i) {
        arrays += '[';
        keys += ".a";
    }
    EXPECT_FALSE(read_toml(arrays));
    EXPECT_FALSE(read_toml(keys + " = 1"));
    EXPECT_FALSE(read_toml("[" + keys + "]"));
    std::string wide;
    for (int i = 0; i < 10'000; ++i) {
        wide += "a" + std::to_string(i) + " = 1\n";
    }
    EXPECT_FALSE(read_toml(wide)) << "each key is looked for among the others";
}

} // namespace
