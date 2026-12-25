// A file may hold code of other languages: `R"js(...)js"` in C++, a fence in Markdown. What is
// read of the guest shares the host's tables, so whatever names a row of them has to go along
// when rows are dropped. Bun has such a file, and its whole index was refused for it.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/index/file_record.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FileFacts;

FileFacts facts_of(std::string_view language, std::string_view source) {
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    analysis::extract::ExtractContext context;
    context.registry = &languages;
    return analysis::extract::extract_file_facts(*languages.find(language), source, context)
        .value();
}

/// Throws CacheRejected for facts whose rows do not fit each other.
void store_and_read(const FileFacts& facts) {
    const indexer::Extracted extracted({}, facts,
                                       std::vector<indexer::DefDigest>(facts.defs.size()));
    cache::ByteWriter writer;
    cache::encode_extracted(writer, extracted);
    const auto bytes = writer.take();
    cache::ByteReader reader(bytes, "guest facts fixture");
    (void)cache::decode_extracted(reader);
}

/// How many arguments the only call of `name` passes, by the arity column; 255 for none.
int passed(const FileFacts& facts, std::string_view name) {
    const auto& arity = facts.cpp->arity;
    for (std::size_t i = 0; i < arity.call.size(); ++i) {
        if (facts.str(facts.refs.name.at(arity.call[i])) == name) {
            return arity.passed[i];
        }
    }
    return 255;
}

// `block` and `at` are keys that nothing says the type of: they are dropped after the calls of
// the host were counted.
TEST(FactsOfGuests, AKeyDroppedInAGuestMovesTheCallsAfterIt) {
    const auto facts = facts_of("cpp", "void before(Box b) { first(b); }\n"
                                       "const char* script = R\"js(\n"
                                       "  show({ block, at: 'x', to: y });\n"
                                       ")js\";\n"
                                       "void after(Box b) { last(b, 1, 2); }\n");
    EXPECT_EQ(passed(facts, "first"), 1);
    EXPECT_EQ(passed(facts, "last"), 3);
    ASSERT_EQ(facts.cpp->argument_call.size(), 2U);
    EXPECT_EQ(facts.str(facts.refs.name.at(facts.cpp->argument_call.at(1))), "last");
    EXPECT_NO_THROW(store_and_read(facts));
}

TEST(FactsOfGuests, EveryLanguagesSampleInAStringAndInAFenceCanBeReadBack) {
    int samples = 0;
    for (const auto& entry : fs::recursive_directory_iterator(ULSP_PLUGIN_SAMPLES)) {
        const auto language = entry.path().parent_path().filename().string();
        if (!entry.is_regular_file() || entry.path().extension() == ".golden" ||
            analysis::parse::LanguageRegistry::builtin().find(language) == nullptr) {
            continue;
        }
        std::ostringstream text;
        text << std::ifstream(entry.path(), std::ios::binary).rdbuf();
        const std::string sample = text.str();
        SCOPED_TRACE(entry.path().string());
        ++samples;
        const std::string calls = "void f(Box b) { g(b, 1, X); }\n";
        const std::string quoted =
            "const char* s = R\"" + language + "(" + sample + ")" + language + "\";\n";
        EXPECT_NO_THROW(store_and_read(facts_of(language, sample)));
        EXPECT_NO_THROW(store_and_read(facts_of("cpp", calls + quoted + calls + quoted + calls)));
        EXPECT_NO_THROW(store_and_read(facts_of(
            "markdown", "```" + language + "\n" + sample + "\n```\n\n```cpp\n" + calls + "```\n")));
    }
    EXPECT_GT(samples, 60);
}

} // namespace
} // namespace ulsp::test
