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

indexer::RecordPtr indexed_facts(const analysis::parse::Language& lang, std::string_view path,
                                 std::string_view bytes) {
    auto record = std::make_shared<indexer::FileRecord>();
    record->path = path;
    const auto key = analysis::extract::facts_key(lang, bytes);
    record->content = key.content;
    auto facts = analysis::extract::extract_file_facts(lang, bytes, context()).value();
    const auto defs = facts.defs.size();
    record->extracted = std::make_shared<indexer::Extracted>(key, std::move(facts),
                                                             std::vector<indexer::DefDigest>(defs));
    return record;
}

TEST(EngineRecentTrees, RejectsDirectivesAndChangesOutsideOrdinaryTailTrivia) {
    const auto& py = language("python");
    const std::string before = "def f(*, value):\n    return value\n";
    const auto prior = indexed_facts(py, "file.py", before);
    for (const auto* suffix : {"# type: ignore\n", "# noqa F841\n", "# pragma no cover\n",
                               "f(value=42)\n", "    # Indented tail comment\n"}) {
        SCOPED_TRACE(suffix);
        indexer::RecentTrees trees;
        (void)trees.extract("file.py", py, before, context());
        const auto after = before + suffix;
        const auto updated = trees.extract("file.py", py, after, context(), prior);
        EXPECT_FALSE(updated.reused);
        EXPECT_EQ(encoded(updated.facts.value()), fresh(py, after));
    }
}

TEST(EngineRecentTrees, OnlyTheSamePathAndExactBuiltinPythonCanReuseFacts) {
    const auto& py = language("python");
    const std::string before = "def f(*, value):\n    return value\n";
    const std::string after = before + "\n# Plain tail comment\n";
    const analysis::parse::Language custom(py.spec());
    const auto verify = [&](const auto& lang, const indexer::RecordPtr& record) {
        indexer::RecentTrees trees;
        (void)trees.extract("file.py", lang, before, context());
        const auto updated = trees.extract("file.py", lang, after, context(), record);
        EXPECT_FALSE(updated.reused);
        EXPECT_EQ(encoded(updated.facts.value()), fresh(lang, after));
    };
    verify(py, indexed_facts(py, "other.py", before));
    verify(py, indexed_facts(py, "file.py", before + "# Another indexed body\n"));
    verify(custom, indexed_facts(custom, "file.py", before));
}

TEST(EngineRecentTrees, ABlankTailEditRequiresCompletePriorFacts) {
    const auto& py = language("python");
    const std::string before = "def f(*, value):\n    return value\n";
    const std::string after = before + "\n \t\n";
    const auto complete = indexed_facts(py, "file.py", before);
    const auto verify = [&](const indexer::RecordPtr& record, bool should_reuse) {
        indexer::RecentTrees trees;
        (void)trees.extract("file.py", py, before, context());
        const auto updated = trees.extract("file.py", py, after, context(), record);
        EXPECT_EQ(updated.reused, should_reuse);
        EXPECT_EQ(encoded(updated.facts.value()), fresh(py, after));
    };
    verify(complete, true);
    auto facts = complete->extracted->facts();
    facts.partial = true;
    auto incomplete = std::make_shared<indexer::FileRecord>(*complete);
    incomplete->extracted = std::make_shared<indexer::Extracted>(
        complete->extracted->key, std::move(facts), complete->extracted->digests());
    verify(incomplete, false);
}

TEST(EngineRecentTrees, AnOrdinaryTailEditStillPerformsPeriodicFullExtraction) {
    const auto& py = language("python");
    indexer::RecentTrees trees;
    const std::string source = "def f(*, value):\n    return value\n";
    (void)trees.extract("file.py", py, source, context());
    auto prior = indexed_facts(py, "file.py", source);
    for (std::uint32_t i = 1; i <= analysis::parse::InteractiveTree::kDefaultFullReparseEvery;
         ++i) {
        SCOPED_TRACE(i);
        const auto after = source + "# Plain note " + std::to_string(i) + '\n';
        const auto updated = trees.extract("file.py", py, after, context(), prior);
        const bool periodic = i == analysis::parse::InteractiveTree::kDefaultFullReparseEvery;
        EXPECT_EQ(updated.incremental, !periodic);
        EXPECT_EQ(updated.reused, !periodic);
        EXPECT_EQ(encoded(updated.facts.value()), fresh(py, after));
        prior = indexed_facts(py, "file.py", after);
    }
}

} // namespace
