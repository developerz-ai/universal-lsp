// The cache's building blocks as pure units: the byte and column codecs, FileFacts round
// trips and the Merkle tree.
#include "analysis/extract/file_facts.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/cache/merkle.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/arena.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace ulsp::test {
namespace {

TEST(EngineColdBlock, CompactAndRawBlocksRoundTripAndRejectATruncatedFrame) {
    std::string input;
    for (int i = 0; i < 100; ++i) {
        input += "A stored section repeats a similar symbol and path ";
        input += std::to_string(i);
    }
    std::string scratch;
    const auto packed = cache::encode_cold_block(input);
    EXPECT_LT(packed.size(), input.size() / 2);
    EXPECT_EQ(cache::decode_cold_block(packed, scratch), input);
    EXPECT_THROW(
        cache::decode_cold_block(std::string_view(packed).substr(0, packed.size() - 1), scratch),
        cache::CacheRejected);
    const auto raw = cache::encode_cold_block("abc");
    EXPECT_EQ(raw.size(), 4U);
    EXPECT_EQ(cache::decode_cold_block(raw, scratch), "abc");
}

TEST(EngineByteCodec, ReaderIsBoundsChecked) {
    cache::ByteWriter w;
    w.u32(7);
    w.str("hello");
    w.pods(std::vector<std::uint64_t>{1, 2, 3});
    const std::string bytes = w.take();
    cache::ByteReader r(bytes, "T");
    EXPECT_EQ(r.u32(), 7U);
    EXPECT_EQ(r.str(), "hello");
    EXPECT_EQ(r.pods<std::uint64_t>(), (std::vector<std::uint64_t>{1, 2, 3}));
    EXPECT_TRUE(r.done());
    cache::ByteReader cut(std::string_view(bytes).substr(0, 9), "T");
    cut.u32();
    EXPECT_THROW(static_cast<void>(cut.str()), cache::CacheRejected);
    cache::ByteReader huge("\xff\xff\xff\x7f", "T");
    EXPECT_THROW(static_cast<void>(huge.pods<std::uint64_t>()), cache::CacheRejected);
}

TEST(EngineByteCodec, VarintsRoundTripAndRejectOverlongOrOversizedEncodings) {
    cache::ByteWriter w;
    for (const std::uint64_t v : {0ULL, 1ULL, 127ULL, 128ULL, 0xffffffffULL, ~0ULL}) {
        w.varint(v);
    }
    const std::string bytes = w.take();
    EXPECT_EQ(bytes.size(), 1U + 1 + 1 + 2 + 5 + 10);
    cache::ByteReader r(bytes, "V");
    for (const std::uint64_t v : {0ULL, 1ULL, 127ULL, 128ULL, 0xffffffffULL, ~0ULL}) {
        EXPECT_EQ(r.varint(), v);
    }
    EXPECT_TRUE(r.done());
    cache::ByteReader overlong(std::string_view("\x80\x00", 2), "V");
    EXPECT_THROW(static_cast<void>(overlong.varint()), cache::CacheRejected);
    cache::ByteReader wide("\xff\xff\xff\xff\xff\xff\xff\xff\xff\x7f", "V");
    EXPECT_THROW(static_cast<void>(wide.varint()), cache::CacheRejected);
    cache::ByteReader cut("\x80", "V");
    EXPECT_THROW(static_cast<void>(cut.varint()), cache::CacheRejected);
}

TEST(EngineColumnCodec, RoundTripsEdgeValuesAndRejectsWhatDoesNotFit) {
    using analysis::extract::kNone;
    using analysis::extract::Range;
    using analysis::extract::StrRef;
    const std::vector<std::uint32_t> ids{0, kNone, 7, 0xfffffffeU};
    const std::vector<StrRef> refs{{100, 3}, {4, 0}, {0xffffffffU, 0xffffffffU}, {0, 1}};
    const std::vector<Range> ranges{{{50, 40}, 9, 2, 3, 1}, // a span that ends before it begins
                                    {{0, 0xffffffffU}, 0, 0, 0xffffffffU, 0xffffffffU},
                                    {{10, 20}, 1, 0, 1, 10}};
    cache::ByteWriter w;
    cache::columns::put_column(w, ids);
    cache::columns::put_column(w, refs);
    cache::columns::put_column(w, ranges);
    const std::string bytes = w.take();
    cache::ByteReader r(bytes, "C");
    EXPECT_EQ(cache::columns::get_column<std::uint32_t>(r), ids);
    const auto refs_back = cache::columns::get_column<StrRef>(r);
    ASSERT_EQ(refs_back.size(), refs.size());
    for (std::size_t i = 0; i < refs.size(); ++i) {
        // An empty string has no offset worth storing: it comes back at 0.
        EXPECT_EQ(refs_back[i].offset, refs[i].length == 0 ? 0U : refs[i].offset);
        EXPECT_EQ(refs_back[i].length, refs[i].length);
    }
    const auto ranges_back = cache::columns::get_column<Range>(r);
    ASSERT_EQ(ranges_back.size(), ranges.size());
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        EXPECT_EQ(ranges_back[i].bytes, ranges[i].bytes);
        EXPECT_EQ(ranges_back[i].start_line, ranges[i].start_line);
        EXPECT_EQ(ranges_back[i].start_col, ranges[i].start_col);
        EXPECT_EQ(ranges_back[i].end_line, ranges[i].end_line);
        EXPECT_EQ(ranges_back[i].end_col, ranges[i].end_col);
    }
    EXPECT_TRUE(r.done());

    cache::ByteWriter bad;
    bad.varint(1);
    bad.varint(0x100000000ULL); // no 32 bits hold it
    const std::string b = bad.take();
    cache::ByteReader too_wide(b, "C");
    EXPECT_THROW(static_cast<void>(cache::columns::get_column<std::uint32_t>(too_wide)),
                 cache::CacheRejected);
    cache::ByteWriter negative;
    negative.varint(1);
    negative.varint(1);
    negative.varint(cache::columns::zigzag(-1)); // an offset before the first byte
    const std::string n = negative.take();
    cache::ByteReader before_start(n, "C");
    EXPECT_THROW(static_cast<void>(cache::columns::get_column<StrRef>(before_start)),
                 cache::CacheRejected);
}

// Most references have no receiver and no receiver type, and most ranges are
// one line of ASCII: those cost a byte less each, the bulk of the facts. A
// column's row count is a varint: a file's facts are ~30 short columns.
TEST(EngineColumnCodec, EmptyStringsAndOneLineRangesCostLess) {
    using analysis::extract::Range;
    using analysis::extract::StrRef;
    cache::ByteWriter empty;
    cache::columns::put_column(empty, std::vector<std::uint32_t>{});
    EXPECT_EQ(empty.size(), 1U);
    cache::ByteWriter strings;
    cache::columns::put_column(strings, std::vector<StrRef>(100));
    EXPECT_EQ(strings.size(), 1U + 100U);
    // begin +0, length 5, line +0, column 4, "one line, end column implied".
    const Range one_line{{10, 15}, 3, 4, 3, 9};
    std::vector<Range> ranges(100, one_line);
    cache::ByteWriter w;
    cache::columns::put_column(w, ranges);
    EXPECT_EQ(w.size(), 1U + 100U * 5U);
    const std::string bytes = w.take();
    cache::ByteReader r(bytes, "C");
    const auto back = cache::columns::get_column<Range>(r);
    ASSERT_EQ(back.size(), 100U);
    EXPECT_EQ(back[99].bytes, one_line.bytes);
    EXPECT_EQ(back[99].end_line, 3U);
    EXPECT_EQ(back[99].end_col, 9U);
}

TEST(EngineFactsCodec, RoundTripsRealFacts) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto* ts = registry.find("typescript");
    ASSERT_NE(ts, nullptr);
    const std::string text =
        "/** Doc. */\nexport class A { run(x: number) { return helper(x); } }\n"
        "import { helper } from './h';\n";
    const core::ArenaScope scope;
    std::string prose;
    auto facts = analysis::extract::extract_file_facts(*ts, text,
                                                       {.registry = &registry,
                                                        .stop = {},
                                                        .scratch = scope.resource(),
                                                        .skip = {},
                                                        .prose = &prose});
    std::vector<indexer::DefDigest> digests;
    std::vector<std::string> heads;
    for (std::size_t i = 0; i < facts.value().defs.size(); ++i) {
        // Each way of two of its hashes to say nothing new, and none.
        digests.push_back({i, i % 2 == 0 ? i : i * 2, i % 3 == 0 ? 0 : i * 3});
        heads.push_back(i == 0 ? std::string() : "doc " + std::to_string(i));
    }
    const std::string docs = indexer::encode_docs(heads);
    const indexer::Extracted ex(analysis::extract::facts_key(*ts, text), std::move(facts).value(),
                                std::move(digests), {},
                                {.words = "words", .docs = docs, .prose = prose});
    EXPECT_EQ(ex.doc_heads(), heads);
    cache::ByteWriter w;
    cache::encode_extracted(w, ex);
    const auto bytes = std::make_shared<const std::string>(w.take());
    // Eager (no owner for the bytes) and lazy (their owner kept alive) decode
    // to the same facts.
    for (const bool lazy : {false, true}) {
        SCOPED_TRACE(lazy ? "lazy" : "eager");
        cache::ByteReader r(*bytes, "EXTRACTED");
        const auto back = cache::decode_extracted(r, lazy ? bytes : nullptr);
        EXPECT_TRUE(r.done());
        EXPECT_EQ(back->key, ex.key);
        EXPECT_EQ(back->summary(), ex.summary());
        EXPECT_EQ(back->decoded(), !lazy) << "the summary is read without decoding";
        // Re-encoded, an entry is byte-identical; a lazy one copies its bytes
        // and stays undecoded.
        cache::ByteWriter again;
        cache::encode_extracted(again, *back);
        EXPECT_EQ(again.take(), *bytes);
        EXPECT_EQ(back->beside().words, "words");
        EXPECT_EQ(back->doc_heads(), heads);
        EXPECT_EQ(back->prose().at(4, 7), analysis::extract::ProseKind::comment) << "Doc";
        EXPECT_EQ(back->prose().at(12, 18), std::nullopt) << "export";
        EXPECT_EQ(back->decoded(), !lazy) << "what is beside the facts needs none of them";
        EXPECT_EQ(back->digests(), ex.digests());
        EXPECT_TRUE(back->decoded());
        const auto& f = back->facts();
        const auto& want = ex.facts();
        EXPECT_EQ(f.strings, want.strings);
        EXPECT_EQ(f.defs.size(), want.defs.size());
        EXPECT_EQ(f.refs.size(), want.refs.size());
        EXPECT_EQ(f.imports.size(), want.imports.size());
        // Every refs column the resolver indexes by ref id must come back whole.
        EXPECT_EQ(f.refs.enclosing, want.refs.enclosing);
        EXPECT_EQ(f.refs.receiver_is_path, want.refs.receiver_is_path);
        for (std::size_t i = 0; i < want.defs.size(); ++i) {
            EXPECT_EQ(f.str(f.defs.qualified_name[i]), want.str(want.defs.qualified_name[i]));
            EXPECT_EQ(f.defs.range[i].bytes, want.defs.range[i].bytes);
        }
    }
    // Every truncation is rejected, never a short read.
    for (std::size_t cut = 0; cut < bytes->size(); cut += 7) {
        cache::ByteReader t(std::string_view(*bytes).substr(0, cut), "EXTRACTED");
        EXPECT_THROW(static_cast<void>(cache::decode_extracted(t)), cache::CacheRejected) << cut;
    }
}

// A map of a file's comments that is damaged is a damaged entry, whose index is built anew: read
// all the same, it would say of code that it is a comment.
TEST(EngineFactsCodec, ADamagedMapOfTheCommentsIsADamagedEntry) {
    for (const std::string prose : {"\x02", "\x01\x05"}) {
        const indexer::Extracted ex({}, analysis::extract::FileFacts{}, {}, {},
                                    {.words = {}, .docs = {}, .prose = prose});
        cache::ByteWriter w;
        cache::encode_extracted(w, ex);
        const auto bytes = std::make_shared<const std::string>(w.take());
        cache::ByteReader r(*bytes, "EXTRACTED");
        const auto back = cache::decode_extracted(r, bytes);
        EXPECT_THROW((void)back->prose(), cache::CacheRejected);
    }
}

// An answer that says there is no test asks this of every file, and a start from a cache whether
// the file has a part in what no name of it leads to (resolve::Saved).
TEST(EngineFactsCodec, ALazyEntrySaysWithoutDecodingWhatIsInIt) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();

    struct Source {
        const char* language;
        std::string text;
        bool tests;
        bool named = false; // what only its name calls a test
        bool provides = false;
        bool sets_autoload = false;
    };

    for (const auto& [language, text, tests, named, provides, sets_autoload] :
         {Source{"rust", "fn doubles() {}\n", false},
          Source{"rust", "#[test]\nfn doubles() {}\n", true},
          Source{"python", "@pytest.fixture\ndef till(): ...\n", false, false, true},
          Source{"ruby", "config.autoload_paths << 'extras'\n", false, false, false, true},
          Source{"ruby", "class Probe\n  def test_it\n  end\nend\n", false, true}}) {
        SCOPED_TRACE(text);
        const auto* spec = registry.find(language);
        ASSERT_NE(spec, nullptr);
        const core::ArenaScope scope;
        auto facts = analysis::extract::extract_file_facts(
            *spec, text,
            {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
        const std::vector<indexer::DefDigest> digests(facts.value().defs.size());
        const indexer::Extracted ex(analysis::extract::facts_key(*spec, text),
                                    std::move(facts).value(), digests);
        cache::ByteWriter w;
        cache::encode_extracted(w, ex);
        const auto bytes = std::make_shared<const std::string>(w.take());
        cache::ByteReader r(*bytes, "EXTRACTED");
        const auto back = cache::decode_extracted(r, bytes);
        EXPECT_EQ(back->summary().tests, tests);
        EXPECT_EQ(back->summary().named_tests, named);
        EXPECT_EQ(back->summary().provides, provides);
        EXPECT_EQ(back->summary().sets_autoload, sets_autoload);
        EXPECT_FALSE(back->decoded());
    }
}

// The resolver's view of a cached entry (resolve::FactsSource): a surface
// that stays, references lent for one resolution and never kept.
TEST(EngineFactsCodec, ALazyEntryKeepsOnlyItsSurfaceAndLendsItsReferences) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto* ts = registry.find("typescript");
    ASSERT_NE(ts, nullptr);
    const std::string text = "import { A, helper } from './a';\n"
                             "export class B extends A { run(x: number) { return helper(x); } }\n"
                             "const label = 'text';\n";
    const core::ArenaScope scope;
    auto parsed = analysis::extract::extract_file_facts(
        *ts, text, {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
    const auto defs = parsed.value().defs.size();
    const auto ex = std::make_shared<const indexer::Extracted>(
        analysis::extract::facts_key(*ts, text), std::move(parsed).value(),
        std::vector<indexer::DefDigest>(defs));
    const auto& want = ex->facts();
    const auto inherits =
        static_cast<std::size_t>(std::count(want.refs.context.begin(), want.refs.context.end(),
                                            analysis::extract::RefContext::inherit));
    ASSERT_EQ(inherits, 1U);
    ASSERT_GT(want.refs.size(), inherits);
    EXPECT_EQ(&ex->surface(), &want) << "parsed: the surface is the facts";
    EXPECT_EQ(ex->full().get(), &want);
    cache::ByteWriter w;
    cache::encode_extracted(w, *ex);
    const auto bytes = std::make_shared<const std::string>(w.take());

    const auto lazy = [&] {
        cache::ByteReader r(*bytes, "EXTRACTED");
        return cache::decode_extracted(r, bytes);
    };
    const auto back = lazy();
    const auto& surface = back->surface();
    EXPECT_FALSE(back->decoded()) << "a surface is not the facts";
    EXPECT_EQ(&back->surface(), &surface) << "decoded once";
    EXPECT_EQ(surface.language, want.language);
    // Its text is what its columns name (FactsCodec.ASurfaceKeepsTheTextItNamesAndNoOther).
    for (std::size_t d = 0; d < defs; ++d) {
        EXPECT_EQ(surface.str(surface.defs.name[d]), want.str(want.defs.name[d]));
        EXPECT_EQ(surface.str(surface.defs.qualified_name[d]),
                  want.str(want.defs.qualified_name[d]));
    }
    EXPECT_EQ(surface.defs.kind, want.defs.kind);
    EXPECT_EQ(surface.defs.parent, want.defs.parent);
    EXPECT_EQ(surface.defs.range.size(), defs);
    EXPECT_EQ(surface.imports.size(), want.imports.size());
    EXPECT_EQ(surface.imports.bound_names.size(), want.imports.bound_names.size());
    EXPECT_EQ(surface.bindings.size(), want.bindings.size());
    EXPECT_EQ(surface.tests.size(), want.tests.size());
    EXPECT_TRUE(surface.literals.label.empty());
    // A class's bases are what another file's member lookup reads: kept, in
    // order, every column; nothing else.
    ASSERT_EQ(surface.refs.size(), inherits);
    EXPECT_EQ(surface.refs.context[0], analysis::extract::RefContext::inherit);
    EXPECT_EQ(surface.str(surface.refs.name[0]), "A");
    EXPECT_EQ(surface.refs.enclosing.size(), inherits);
    EXPECT_EQ(surface.refs.receiver_via.size(), inherits);
    EXPECT_EQ(surface.refs.guarded.size(), inherits);
    EXPECT_EQ(surface.refs.mixin.size(), inherits);

    const auto full = back->full();
    EXPECT_EQ(full->strings, want.strings);
    EXPECT_EQ(full->refs.context, want.refs.context);
    EXPECT_EQ(full->refs.enclosing, want.refs.enclosing);
    EXPECT_EQ(full->literals.label.size(), want.literals.label.size());
    EXPECT_FALSE(back->decoded()) << "lent, not kept";
    EXPECT_NE(back->full().get(), full.get());

    // Decoded for an answer first, the facts serve both.
    const auto answered = lazy();
    const auto& facts = answered->facts();
    EXPECT_EQ(&answered->surface(), &facts);
    EXPECT_EQ(answered->full().get(), &facts);
}

TEST(EngineFactsCodec, RoundTripsEveryRefColumn) {
    // A column the codec forgets decodes empty, and the resolver indexes past it.
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto* rust = registry.find("rust");
    ASSERT_NE(rust, nullptr);
    const std::string text = "fn main() { let s = String::new(); s.len(); }\n";
    const core::ArenaScope scope;
    auto facts = analysis::extract::extract_file_facts(
        *rust, text, {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
    const auto defs = facts.value().defs.size();
    const indexer::Extracted ex(analysis::extract::facts_key(*rust, text), std::move(facts).value(),
                                std::vector<indexer::DefDigest>(defs));
    const auto& refs = ex.facts().refs;
    ASSERT_EQ(refs.receiver_is_path.size(), refs.size());
    ASSERT_NE(std::count(refs.receiver_is_path.begin(), refs.receiver_is_path.end(), 1), 0);
    cache::ByteWriter w;
    cache::encode_extracted(w, ex);
    const std::string bytes = w.take();
    cache::ByteReader r(bytes, "EXTRACTED");
    const auto back = cache::decode_extracted(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(back->facts().refs.context, refs.context);
    EXPECT_EQ(back->facts().refs.enclosing, refs.enclosing);
    EXPECT_EQ(back->facts().refs.receiver_is_path, refs.receiver_is_path);
    EXPECT_EQ(back->facts().refs.receiver_via, refs.receiver_via);
    EXPECT_EQ(back->facts().refs.guarded, refs.guarded);
    EXPECT_EQ(back->facts().refs.mixin, refs.mixin);
}

TEST(EngineFactsCodec, PythonKeywordMetadataSurvivesCheckpointEncoding) {
    constexpr std::string_view text = "def f(pos, /, named):\n"
                                      "    pass\n"
                                      "f(1, named=2)\n";
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto* python = registry.find("python");
    ASSERT_NE(python, nullptr);
    const core::ArenaScope scope;
    auto facts = analysis::extract::extract_file_facts(
        *python, text,
        {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
    ASSERT_TRUE(facts.has_value());
    const auto defs = facts.value().defs.size();
    const indexer::Extracted ex(analysis::extract::facts_key(*python, text),
                                std::move(facts).value(), std::vector<indexer::DefDigest>(defs));
    ASSERT_EQ(ex.facts().params.size(), 2U);
    EXPECT_EQ(ex.facts().params.keyword, (std::vector<std::uint8_t>{0, 1}));
    ASSERT_EQ(ex.facts().refs.keyword_labels.size(), 1U);
    cache::ByteWriter writer;
    cache::encode_extracted(writer, ex);
    const std::string bytes = writer.take();
    cache::ByteReader reader(bytes, "EXTRACTED");
    const auto restored = cache::decode_extracted(reader);
    EXPECT_TRUE(reader.done());
    const auto& params = restored->facts().params;
    EXPECT_EQ(params.owner, ex.facts().params.owner);
    EXPECT_EQ(params.span, ex.facts().params.span);
    EXPECT_EQ(params.keyword, ex.facts().params.keyword);
    ASSERT_EQ(params.name.size(), 2U);
    EXPECT_EQ(restored->facts().str(params.name[1]), "named");
    EXPECT_EQ(restored->facts().refs.keyword_labels, ex.facts().refs.keyword_labels);
    EXPECT_EQ(restored->facts().refs.keyword_calls, ex.facts().refs.keyword_calls);
}

TEST(EngineFactsCodec, JavaStaticSignaturesSurviveCheckpointEncoding) {
    constexpr std::string_view text =
        "package p; class Tools { static void run(int value) {} void own() {} }";
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto* java = registry.find("java");
    ASSERT_NE(java, nullptr);
    const core::ArenaScope scope;
    auto facts = analysis::extract::extract_file_facts(
        *java, text, {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
    ASSERT_TRUE(facts.has_value());
    const auto defs = facts.value().defs.size();
    const indexer::Extracted ex(analysis::extract::facts_key(*java, text), std::move(facts).value(),
                                std::vector<indexer::DefDigest>(defs));
    const auto& signatures = ex.facts().defs.parameters;
    ASSERT_EQ(
        std::ranges::count_if(signatures, [&](auto s) { return ex.facts().str(s) == "(int)"; }), 1);
    cache::ByteWriter writer;
    cache::encode_extracted(writer, ex);
    const auto bytes = std::make_shared<const std::string>(writer.take());
    cache::ByteReader reader(*bytes, "EXTRACTED");
    const auto restored = cache::decode_extracted(reader, bytes);
    EXPECT_TRUE(reader.done());
    const auto& surface = restored->surface();
    ASSERT_EQ(surface.defs.parameters.size(), signatures.size());
    for (std::uint32_t row = 0; row < signatures.size(); ++row) {
        EXPECT_EQ(surface.parameters_of(row), ex.facts().parameters_of(row));
    }
}

core::Hash128 h(std::uint64_t v) {
    return {v, v};
}

TEST(EngineMerkle, EqualTreesShareARootAndDiffWalksOnlyWhatDiffers) {
    std::vector<cache::MerkleLeaf> leaves;
    for (int d = 0; d < 20; ++d) {
        for (int f = 0; f < 5; ++f) {
            leaves.push_back(
                {"dir" + std::to_string(d) + "/f" + std::to_string(f) + ".ts",
                 h((static_cast<std::uint64_t>(d) * 10) + static_cast<std::uint64_t>(f))});
        }
    }
    const auto a = cache::MerkleTree::build(leaves);
    EXPECT_EQ(a.root(), cache::MerkleTree::build(leaves).root());
    leaves[7].hash = h(999);                    // dir1/f2.ts modified
    leaves.push_back({"dir3/new.ts", h(1000)}); // added
    leaves.erase(leaves.begin() + 50);          // dir10/f0.ts removed
    const auto b = cache::MerkleTree::build(leaves);
    EXPECT_NE(a.root(), b.root());
    const auto [changed, compared] = cache::MerkleTree::diff(a, b);
    EXPECT_EQ(changed, (std::vector<std::string>{"dir1/f2.ts", "dir10/f0.ts", "dir3/new.ts"}));
    EXPECT_LE(compared, 4U); // the root and the three dirty directories, not all twenty
    EXPECT_TRUE(cache::MerkleTree::diff(a, a).first.empty());
    const auto restored = cache::MerkleTree::from_entries({b.entries().begin(), b.entries().end()});
    EXPECT_EQ(restored.root(), b.root());
    EXPECT_THROW(cache::MerkleTree::build({{"a", h(1)}, {"a", h(2)}}), core::InvariantError);
}

} // namespace
} // namespace ulsp::test
