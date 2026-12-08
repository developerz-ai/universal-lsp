#include "engine/core/error.hpp"
#include "workspace/toml_lite.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

namespace toml = ulsp::workspace::toml;
using ulsp::core::ConfigError;

std::string error_of(std::string_view text) {
    try {
        static_cast<void>(toml::parse(text, "t.toml"));
    } catch (const ConfigError& e) {
        return e.what();
    }
    return "<no error>";
}

TEST(EngineTomlLite, ParsesEverySupportedValueKind) {
    const auto doc = toml::parse(R"(# leading comment
[index]
include = ["src/**", 'lib/'] # trailing comment
exclude = [
  "a",   # inside an array
  "b",
]
empty = []

[watch]
quiet_ms = 1_500
neg = -3
on = true
off = false

[languages]
"*.h" = "cpp"
bare-key_1 = 'lit\eral'
)",
                                 "t.toml");
    const auto& index = doc.at("index");
    EXPECT_EQ(std::get<std::vector<std::string>>(index.find("include")->value),
              (std::vector<std::string>{"src/**", "lib/"}));
    EXPECT_EQ(std::get<std::vector<std::string>>(index.find("exclude")->value),
              (std::vector<std::string>{"a", "b"}));
    EXPECT_TRUE(std::get<std::vector<std::string>>(index.find("empty")->value).empty());
    EXPECT_EQ(index.find("exclude")->line, 4U);
    const auto& watch = doc.at("watch");
    EXPECT_EQ(std::get<std::int64_t>(watch.find("quiet_ms")->value), 1500);
    EXPECT_EQ(std::get<std::int64_t>(watch.find("neg")->value), -3);
    EXPECT_TRUE(std::get<bool>(watch.find("on")->value));
    EXPECT_FALSE(std::get<bool>(watch.find("off")->value));
    const auto& languages = doc.at("languages");
    EXPECT_EQ(std::get<std::string>(languages.find("*.h")->value), "cpp");
    EXPECT_EQ(std::get<std::string>(languages.find("bare-key_1")->value), "lit\\eral");
    EXPECT_EQ(languages.entries.front().first, "*.h"); // file order kept
}

TEST(EngineTomlLite, BasicStringEscapesIncludingAstralCodePoints) {
    const auto doc = toml::parse("[t]\nk = \"q\\\" b\\\\ n\\n t\\t e\\u00e9 g\\U0001F600\"\n", "t");
    EXPECT_EQ(std::get<std::string>(doc.at("t").find("k")->value),
              "q\" b\\ n\n t\t e\xC3\xA9 g\xF0\x9F\x98\x80");
}

TEST(EngineTomlLite, CrlfLineEndingsAndNoTrailingNewline) {
    const auto doc = toml::parse("[t]\r\na = 1\r\nb = \"x\"", "t");
    EXPECT_EQ(std::get<std::int64_t>(doc.at("t").find("a")->value), 1);
    EXPECT_EQ(std::get<std::string>(doc.at("t").find("b")->value), "x");
}

TEST(EngineTomlLite, DottedTableHeaders) {
    const auto doc = toml::parse("[a.b]\nk = 1\n", "t");
    EXPECT_EQ(std::get<std::int64_t>(doc.at("a.b").find("k")->value), 1);
}

TEST(EngineTomlLite, ErrorsNameSourceLineAndKey) {
    EXPECT_NE(error_of("[t]\nk = 1\nk = 2\n").find("t.toml:3: key 't.k' is set twice"),
              std::string::npos);
    EXPECT_NE(error_of("[t]\n[t]\n").find("t.toml:2: table [t] is declared twice"),
              std::string::npos);
    EXPECT_NE(error_of("[t]\nk = 1.5\n").find("t.toml:2: value for key 't.k' is not a decimal"),
              std::string::npos);
}

TEST(EngineTomlLite, RejectsEverythingOutsideTheSubset) {
    const std::vector<std::string> bad = {
        "[t]\nk = 1979-05-27\n",           // date
        "[t]\nk = 0x10\n",                 // hex
        "[t]\nk = 01\n",                   // leading zero
        "[t]\nk = 1__0\n",                 // double underscore
        "[t]\nk = 1_\n",                   // trailing underscore
        "[t]\nk = {a = 1}\n",              // inline table
        "[[t]]\n",                         // array of tables
        "[t]\na.b = 1\n",                  // dotted key
        "[t]\nk = \"\"\"x\"\"\"\n",        // multi-line string
        "[t]\nk = [1, 2]\n",               // non-string array
        "[t]\nk = \"open\n",               // unterminated string
        "[t]\nk = [\"a\"\n",               // unterminated array
        "[t]\nk = [\"a\" \"b\"]\n",        // missing comma
        "[t]\nk = \"\\q\"\n",              // unknown escape
        "[t]\nk = \"\\uD800\"\n",          // surrogate
        "[t]\nk = \"\\u12\"\n",            // short \u
        "[t]\nk =\n",                      // missing value
        "[t]\nk 1\n",                      // missing '='
        "[t]\nk = 1 2\n",                  // trailing junk
        "[t\n",                            // unterminated header
        "[]\n",                            // empty header
        "[t]\n= 1\n",                      // missing key
        "[t]\nk = truex\n",                // junk after bool
        "[t]\nk = 99999999999999999999\n", // overflow
    };
    for (const std::string& text : bad) {
        EXPECT_THROW(static_cast<void>(toml::parse(text, "t")), ConfigError) << text;
    }
}

TEST(EngineTomlLite, TypeNames) {
    EXPECT_EQ(toml::type_name(toml::Value{true}), "boolean");
    EXPECT_EQ(toml::type_name(toml::Value{std::int64_t{1}}), "integer");
    EXPECT_EQ(toml::type_name(toml::Value{std::string("x")}), "string");
    EXPECT_EQ(toml::type_name(toml::Value{std::vector<std::string>{}}), "array of strings");
}

} // namespace
