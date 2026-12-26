// The position table of docs/engine/position-encoding.md driven through real
// requests in all three encodings: 2- and 3-byte UTF-8, an astral-plane
// emoji (a surrogate pair in UTF-16), a ZWJ sequence, CRLF line endings, a
// position at end of line and at end of file — in and out of the server.
#include "lsp_fixture.hpp"

#include <algorithm>
#include <set>
#include <tuple>

namespace ulsp::test {
namespace {

// Line 0: `s = "é中😀👩‍💻"; t = target()` — `target` is at UTF-8 column 32,
// UTF-16 column 21, UTF-32 column 18; the string literal at column 4 is 22 /
// 11 / 8 units long. CRLF endings; the last line has no newline.
const std::string text = "s = \"\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\xF0\x9F\x91\xA9\xE2\x80\x8D"
                         "\xF0\x9F\x92\xBB\"; t = target()\r\n"
                         "def target():\r\n"
                         "    pass\r\n"
                         "x = target()";

struct Encoding {
    const char* name;
    std::uint32_t target_column;  // `target` on line 0
    std::uint32_t literal_length; // the string literal on line 0
    std::uint32_t inside_emoji;   // a column inside 😀, or 0 when the encoding has none
};

class LspPositions : public LspFixture, public testing::WithParamInterface<Encoding> {
protected:
    void SetUp() override {
        start(std::string("[\"") + GetParam().name + "\"]");
        doc_ = uri("pkg/table.py");
        open(doc_, text, "python");
        settle_index(); // references are all there are, so not before that
    }

    std::vector<std::pair<std::uint32_t, std::uint32_t>> starts(const Reply& r) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
        for (const auto& l : r.result().elements()) {
            const auto s = l.require("range").require("start");
            out.emplace_back(s.require("line").as_uint32(), s.require("character").as_uint32());
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::string doc_;
};

TEST_P(LspPositions, TheEncodingIsNegotiated) {
    EXPECT_EQ(init_.result().require("capabilities").require("positionEncoding").as_string(),
              GetParam().name);
}

TEST_P(LspPositions, OutboundRangesAreInTheNegotiatedUnits) {
    const auto symbols =
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + doc_ + R"("}})")
            .result();
    bool found = false;
    for (const auto& s : symbols.elements()) {
        if (s.require("name").as_string() == "target") {
            const auto r = s.require("selectionRange");
            EXPECT_EQ(r.require("start").require("line").as_int(), 1);
            EXPECT_EQ(r.require("start").require("character").as_int(), 4);
            EXPECT_EQ(r.require("end").require("character").as_int(), 10);
            found = true;
        }
    }
    EXPECT_TRUE(found);
    const auto refs =
        starts(request("textDocument/references",
                       R"({"textDocument":{"uri":")" + doc_ + R"("},"position":)" + position(1, 5) +
                           R"(,"context":{"includeDeclaration":true}})"));
    EXPECT_EQ(refs, (std::vector<std::pair<std::uint32_t, std::uint32_t>>{
                        {0, GetParam().target_column}, {1, 4}, {3, 4}}));
}

TEST_P(LspPositions, InboundPositionsConvertBeforeAnyLookup) {
    const auto from_line0 =
        starts(request("textDocument/definition", at(doc_, 0, GetParam().target_column + 2)));
    EXPECT_EQ(from_line0, (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1, 4}}));
    // The column right after an identifier still names it.
    EXPECT_EQ(starts(request("textDocument/definition", at(doc_, 3, 10))),
              (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1, 4}}));
    // Past the last line: the end of the file (after `()`, on no identifier).
    const Reply past_eof = request("textDocument/definition", at(doc_, 99, 0));
    EXPECT_EQ(past_eof.error(), 0) << past_eof.message();
    EXPECT_TRUE(past_eof.result().is_null());
    // A column past the end of a line clamps to the line's end, before the
    // CRLF: the range covers line 0 and nothing of line 1.
    const Reply clamped = request("textDocument/semanticTokens/range",
                                  R"({"textDocument":{"uri":")" + doc_ + R"("},"range":{"start":)" +
                                      position(0, 0) + R"(,"end":)" + position(0, 999) + "}}");
    ASSERT_EQ(clamped.error(), 0) << clamped.message();
    std::uint32_t line = 0;
    const auto data = clamped.result().require("data").elements();
    for (std::size_t i = 0; i < data.size(); i += 5) {
        line += data[i].as_uint32();
    }
    EXPECT_EQ(line, 0U);
    EXPECT_GE(data.size(), 10U);
}

TEST_P(LspPositions, HalfACharacterIsRejected) {
    if (GetParam().inside_emoji == 0) {
        GTEST_SKIP() << "every column of this encoding is a character boundary";
    }
    const Reply r = request("textDocument/definition", at(doc_, 0, GetParam().inside_emoji));
    EXPECT_EQ(r.error(), -32602) << r.message();
}

TEST_P(LspPositions, SemanticTokenLengthsCountUnits) {
    const auto data =
        request("textDocument/semanticTokens/full", R"({"textDocument":{"uri":")" + doc_ + R"("}})")
            .result()
            .require("data")
            .elements();
    // Absolute positions from the relative encoding.
    std::uint32_t line = 0;
    std::uint32_t character = 0;
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> tokens;
    for (std::size_t i = 0; i + 4 < data.size(); i += 5) {
        const auto delta_line = data[i].as_uint32();
        line += delta_line;
        character = delta_line == 0 ? character + data[i + 1].as_uint32() : data[i + 1].as_uint32();
        tokens.emplace(line, character, data[i + 2].as_uint32());
    }
    EXPECT_TRUE(tokens.contains({0, 4, GetParam().literal_length})) << "the string literal";
    EXPECT_TRUE(tokens.contains({0, GetParam().target_column, 6})) << "`target`";
    EXPECT_TRUE(tokens.contains({3, 4, 6})) << "`target` at end of file";
}

TEST_P(LspPositions, AnEditAcrossTheCrlfKeepsPositionsWhole) {
    // Join lines 2 and 3 by deleting the CRLF between them, then ask again.
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + doc_ +
                                         R"(","version":2},"contentChanges":[{"range":{"start":)" +
                                         position(2, 8) + R"(,"end":)" + position(3, 0) +
                                         R"(},"text":"; "}]})");
    EXPECT_EQ(starts(request("textDocument/definition", at(doc_, 2, 16))),
              (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1, 4}}));
}

INSTANTIATE_TEST_SUITE_P(Encodings, LspPositions,
                         testing::Values(Encoding{"utf-8", 32, 22, 11},
                                         Encoding{"utf-16", 21, 11, 8},
                                         Encoding{"utf-32", 18, 8, 0}),
                         [](const testing::TestParamInfo<Encoding>& param) {
                             std::string name = param.param.name;
                             name.erase(std::remove(name.begin(), name.end(), '-'), name.end());
                             return name;
                         });

} // namespace
} // namespace ulsp::test
