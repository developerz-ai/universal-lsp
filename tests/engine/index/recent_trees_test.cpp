// The trees of recently re-extracted files (engine/index/recent_trees.hpp):
// an agent's save of a file it edited a moment ago reparses incrementally
// against the tree its last extraction left, and the facts are byte-identical
// to a fresh extraction of the same bytes.
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/index/recent_trees.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp;
using analysis::extract::FileFacts;

const analysis::parse::Language& language(std::string_view name) {
    const auto* l = analysis::parse::LanguageRegistry::builtin().find_by_name(name);
    if (l == nullptr) {
        throw std::logic_error("no builtin language " + std::string(name));
    }
    return *l;
}

analysis::extract::ExtractContext context() {
    return {.registry = &analysis::parse::LanguageRegistry::builtin(),
            .stop = {},
            .scratch = std::pmr::get_default_resource(),
            .skip = {}};
}

std::string encoded(const FileFacts& facts) {
    const indexer::Extracted e(analysis::extract::FactsKey{}, facts, {});
    cache::ByteWriter out;
    cache::encode_extracted(out, e);
    return out.take();
}

std::string fresh(const analysis::parse::Language& lang, std::string_view bytes) {
    return encoded(analysis::extract::extract_file_facts(lang, bytes, context()).value());
}

const std::string kV1 = "import os\n\n"
                        "def load(path):\n    return open(path).read()\n\n"
                        "class Store:\n    def get(self, key):\n        return load(key)\n";

TEST(EngineRecentTrees, AnEditedFileReparsesIncrementallyAndEqualsAFreshExtraction) {
    const auto& py = language("python");
    indexer::RecentTrees trees;
    const auto first = trees.extract("pkg/store.py", py, kV1, context());
    EXPECT_FALSE(first.incremental) << "nothing retained yet: a full parse";
    EXPECT_EQ(encoded(first.facts.value()), fresh(py, kV1));

    // A body edit in the middle and a definition appended: both ends of the diff move.
    std::string v2 = kV1;
    v2.replace(v2.find("open(path).read()"), 17, "open(path, 'rb').read().decode()");
    v2 += "\ndef save(path, data):\n    open(path, 'w').write(data)\n";
    const auto second = trees.extract("pkg/store.py", py, v2, context());
    EXPECT_TRUE(second.incremental);
    EXPECT_EQ(encoded(second.facts.value()), fresh(py, v2));

    // Back to a prefix of the old text: a pure deletion.
    const auto third = trees.extract("pkg/store.py", py, kV1, context());
    EXPECT_TRUE(third.incremental);
    EXPECT_EQ(encoded(third.facts.value()), fresh(py, kV1));
}

std::string apply(std::string text, const analysis::parse::TextEdit& e) {
    return text.replace(e.begin, e.end - e.begin, e.replacement);
}

TEST(EngineRecentTrees, TheRecoveredEditIsMinimalAndOnCharacterBoundaries) {
    const auto check = [](std::string_view before, std::string_view after, std::uint32_t begin,
                          std::uint32_t end, std::string_view replacement) {
        SCOPED_TRACE(std::string(before) + " -> " + std::string(after));
        const auto e = indexer::edit_between(before, after);
        EXPECT_EQ(e.begin, begin);
        EXPECT_EQ(e.end, end);
        EXPECT_EQ(e.replacement, replacement);
        EXPECT_EQ(apply(std::string(before), e), after);
    };
    check("abc", "abc", 3, 3, "");
    check("abc", "abXc", 2, 2, "X"); // insertion
    check("abXc", "abc", 2, 3, "");  // deletion
    check("aaa", "aaaa", 3, 3, "a"); // the suffix never overlaps the prefix
    check("", "x", 0, 0, "x");
    // é (c3 a9) -> ê (c3 aa): the lead byte is shared, the edit takes it.
    check("caf\xc3\xa9!", "caf\xc3\xaa!", 3, 5, "\xc3\xaa");
    // 😀 (f0 9f 98 80) -> 😁 (f0 9f 98 81): the last byte differs.
    check("x\xf0\x9f\x98\x80y", "x\xf0\x9f\x98\x81y", 1, 5, "\xf0\x9f\x98\x81");
    // A shared trailing continuation byte stays inside the edit: \xa9 ends é and ©.
    check("\xc3\xa9", "\xc2\xa9", 0, 2, "\xc2\xa9");
}

TEST(EngineRecentTrees, AMultibyteSaveReparsesIncrementallyAndEqualsAFreshExtraction) {
    const auto& py = language("python");
    indexer::RecentTrees trees;
    const std::string v1 = "def caf\xc3\xa9():\n    return '\xc3\xa9t\xc3\xa9'\n";
    const std::string v2 = "def caf\xc3\xa9():\n    return '\xc3\xaat\xc3\xa9 \xf0\x9f\x98\x80'\n";
    (void)trees.extract("u.py", py, v1, context());
    const auto second = trees.extract("u.py", py, v2, context());
    EXPECT_TRUE(second.incremental);
    EXPECT_EQ(encoded(second.facts.value()), fresh(py, v2));
}

TEST(EngineRecentTrees, TheLeastRecentlyExtractedTreeIsDroppedPastCapacity) {
    const auto& py = language("python");
    indexer::RecentTrees trees(2);
    (void)trees.extract("a.py", py, kV1, context());
    (void)trees.extract("b.py", py, kV1, context());
    (void)trees.extract("a.py", py, kV1 + "# a\n", context()); // a is now the most recent
    (void)trees.extract("c.py", py, kV1, context());           // evicts b
    EXPECT_EQ(trees.size(), 2U);
    EXPECT_TRUE(trees.extract("a.py", py, kV1, context()).incremental);
    EXPECT_FALSE(trees.extract("b.py", py, kV1, context()).incremental);
}

TEST(EngineRecentTrees, ALanguageChangeParsesFreshAndALargeFileIsNotRetained) {
    indexer::RecentTrees trees(indexer::RecentTrees::default_capacity, kV1.size());
    (void)trees.extract("x.src", language("python"), kV1, context());
    const std::string ts = "export function load(p: string) { return p; }\n";
    const auto other = trees.extract("x.src", language("typescript"), ts, context());
    EXPECT_FALSE(other.incremental);
    EXPECT_EQ(encoded(other.facts.value()), fresh(language("typescript"), ts));

    const std::string big = kV1 + "# one byte past the limit\n";
    (void)trees.extract("big.py", language("python"), big, context());
    EXPECT_FALSE(trees.extract("big.py", language("python"), big + "# x\n", context()).incremental);
}

TEST(EngineRecentTrees, BytesTheSkipPolicyRefusesAreNotParsedNorRetained) {
    const auto& py = language("python");
    indexer::RecentTrees trees;
    auto ctx = context();
    ctx.skip.max_bytes = 16;
    const auto skipped = trees.extract("a.py", py, kV1, ctx);
    EXPECT_TRUE(skipped.facts.value().unparsed);
    EXPECT_EQ(trees.size(), 0U);
}

} // namespace
