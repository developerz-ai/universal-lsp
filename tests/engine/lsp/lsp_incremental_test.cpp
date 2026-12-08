// Property: a document edited by a random stream of incremental didChange
// notifications, then saved (the forced full reparse), answers exactly what
// a fresh didOpen of the final text answers — symbols and diagnostics. The
// guard against incremental-reparse drift (an incremental tree-sitter parse
// is not guaranteed to equal a fresh one).
#include "lsp_fixture.hpp"

#include <random>

namespace ulsp::test {
namespace {

const std::string seed_text = "import os\n"
                              "\n"
                              "class Store:\n"
                              "    \"\"\"Keeps values.\"\"\"\n"
                              "    def get(self, key):\n"
                              "        return self.values[key]\n"
                              "\n"
                              "    def put(self, key, value):\n"
                              "        self.values[key] = value\n"
                              "\n"
                              "def open_store(path):\n"
                              "    store = Store()\n"
                              "    return store.get(path)\n"
                              "\n"
                              "def main():\n"
                              "    print(open_store(\"é😀\"))\n";

const std::vector<std::string> inserts{"",
                                       "x",
                                       "(",
                                       ")",
                                       ":\n    ",
                                       "return 1\n",
                                       "def g():\n    pass\n",
                                       "class K:\n",
                                       "\"",
                                       "é",
                                       "\xF0\x9F\x98\x80",
                                       "#",
                                       "  ",
                                       "\n",
                                       "[",
                                       "]",
                                       ", ",
                                       "self."};

class LspIncremental : public LspFixture {
protected:
    void SetUp() override { start(R"(["utf-8"])"); }

    /// A result with every `uri` field dropped (the two documents differ in that alone).
    static std::string normalized(const rpc::JsonValue& value) {
        rpc::MutDoc d;
        std::string json = d.write(d.copy(value));
        for (std::size_t at = json.find(R"("uri":")"); at != std::string::npos;
             at = json.find(R"("uri":")", at)) {
            const std::size_t end = json.find('"', at + 7);
            json.erase(at, end + 2 - at);
        }
        return json;
    }

    std::string symbols(const std::string& u) {
        return normalized(
            request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})")
                .result());
    }

    std::string diagnostics_of(const std::string& u, std::int64_t version) {
        return normalized(diagnostics(u, version)->root().require("params").require("diagnostics"));
    }
};

/// A UTF-8 character boundary at or before `at`.
std::size_t boundary(const std::string& text, std::size_t at) {
    while (at > 0 && at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U) {
        --at;
    }
    return at;
}

/// UTF-8 wire position (line, byte column) of byte `at`; lines end at '\n'.
std::pair<std::uint32_t, std::uint32_t> line_column(const std::string& text, std::size_t at) {
    std::uint32_t line = 0;
    std::size_t line_start = 0;
    for (std::size_t i = 0; i < at; ++i) {
        if (text[i] == '\n') {
            ++line;
            line_start = i + 1;
        }
    }
    return {line, static_cast<std::uint32_t>(at - line_start)};
}

TEST_F(LspIncremental, RandomEditStreamsMatchAFreshOpen) {
    for (const std::uint32_t seed : {1U, 7U, 42U, 2026U}) {
        std::mt19937 random(seed);
        std::string text = seed_text;
        const std::string edited = uri("pkg/edited_" + std::to_string(seed) + ".py");
        open(edited, text, "python");
        std::int64_t version = 1;
        for (int step = 0; step < 60; ++step) {
            std::size_t begin = boundary(text, random() % (text.size() + 1));
            std::size_t end = boundary(text, std::min(text.size(), begin + random() % 6));
            if (end < begin) {
                end = begin;
            }
            const std::string& insert = inserts[random() % inserts.size()];
            const auto [bl, bc] = line_column(text, begin);
            const auto [el, ec] = line_column(text, end);
            notify("textDocument/didChange",
                   R"({"textDocument":{"uri":")" + edited + R"(","version":)" +
                       std::to_string(++version) + R"(},"contentChanges":[{"range":{"start":)" +
                       position(bl, bc) + R"(,"end":)" + position(el, ec) + R"(},"text":)" +
                       json_string(insert) + "}]}");
            text.replace(begin, end - begin, insert);
        }
        notify("textDocument/didSave", R"({"textDocument":{"uri":")" + edited + R"("}})");
        const std::string fresh = uri("pkg/fresh_" + std::to_string(seed) + ".py");
        open(fresh, text, "python");

        EXPECT_EQ(symbols(edited), symbols(fresh)) << "seed " << seed << ", text:\n" << text;
        EXPECT_EQ(diagnostics_of(edited, version), diagnostics_of(fresh, 1)) << "seed " << seed;
    }
}

} // namespace
} // namespace ulsp::test
