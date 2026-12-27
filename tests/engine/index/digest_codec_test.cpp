// What a cache leaves unsaid of a definition's hashes (facts_codec.cpp) comes back as it was.
// One that did not would make a changed definition look unchanged, and nothing in an answer
// would show it.
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/facts_codec.hpp"
#include "index_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::DefDigest;

using Digests = std::map<std::string, std::vector<DefDigest>>;

Digests digests_of(const indexer::IndexSnapshot& snap) {
    Digests out;
    for (const auto& record : snap.files()) {
        if (!record->is_config()) {
            out[record->path] = record->extracted->digests();
        }
    }
    return out;
}

/// Facts of `n` definitions, which is all a digest needs beside it.
analysis::extract::FileFacts facts_of(std::size_t n) {
    analysis::extract::FileFacts f;
    f.language = "python";
    f.strings = "f";
    f.defs.kind.assign(n, analysis::extract::DefKind::function);
    f.defs.name.assign(n, {0, 1});
    f.defs.qualified_name.assign(n, {0, 1});
    f.defs.range.resize(n);
    f.defs.name_range.resize(n);
    f.defs.signature.resize(n);
    f.defs.doc.resize(n);
    f.defs.visibility.resize(n);
    f.defs.modifiers.resize(n);
    f.defs.parent.assign(n, analysis::extract::kNone);
    f.defs.ordinal.resize(n);
    f.defs.type.resize(n);
    return f;
}

std::string encoded(const std::vector<DefDigest>& digests) {
    cache::ByteWriter out;
    cache::encode_extracted(out, indexer::Extracted({}, facts_of(digests.size()), digests));
    return out.take();
}

class DigestCodec : public IndexFixture {};

TEST_F(DigestCodec, EveryHashOfEverySampleIsTheOneItsExtractionMade) {
    fs::remove_all(repo());
    copy_tree(ULSP_PLUGIN_SAMPLES, repo());
    Digests made;
    {
        const auto index = open();
        made = digests_of(*index->settle().snapshot);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    const auto index = open();
    index->load_answers();
    ASSERT_EQ(index->load_report().source, indexer::LoadReport::Source::own);
    const auto read = digests_of(*index->snapshot());
    ASSERT_EQ(read.size(), made.size());
    std::size_t both = 0; // the signature is the whole definition
    std::size_t apart = 0;
    std::size_t shaped = 0;
    for (const auto& [path, digests] : made) {
        ASSERT_TRUE(read.contains(path)) << path;
        EXPECT_EQ(read.at(path), digests) << path;
        for (const DefDigest& digest : digests) {
            (digest.signature == digest.body ? both : apart) += 1;
            shaped += digest.shape != 0 ? 1U : 0U;
        }
    }
    EXPECT_GT(both, 100U);
    EXPECT_GT(apart, 100U);
    EXPECT_GT(shaped, 100U) << "else a way to write them goes unread";
}

// Any three numbers, whatever a rule says of them: nothing is left out that does not follow.
TEST_F(DigestCodec, WhatDoesNotFollowIsSaid) {
    constexpr std::uint64_t most = ~std::uint64_t{0};
    const std::vector<DefDigest> digests{{.body = 1, .signature = 2, .shape = 3},
                                         {.body = 4, .signature = 4, .shape = 5},
                                         {.body = 6, .signature = 7, .shape = 0},
                                         {.body = 8, .signature = 8, .shape = 0},
                                         {.body = 0, .signature = 0, .shape = 0},
                                         {.body = 0, .signature = 9, .shape = 9},
                                         {.body = 9, .signature = 0, .shape = 9},
                                         {.body = most, .signature = most, .shape = most},
                                         {.body = most, .signature = most - 1, .shape = 1}};
    const auto bytes = std::make_shared<const std::string>(encoded(digests));
    for (const bool lazy : {false, true}) {
        cache::ByteReader in(*bytes, "digests");
        EXPECT_EQ(cache::decode_extracted(in, lazy ? bytes : nullptr)->digests(), digests) << lazy;
        EXPECT_TRUE(in.done());
    }
}

/// The entry `bytes` with the facts' body replaced by `change(body)`.
template <class Change>
std::string rewritten(const std::string& bytes, Change&& change) {
    cache::ByteReader in(bytes, "entry");
    for (int i = 0; i < 3; ++i) {
        (void)in.u64(); // FactsKey
    }
    (void)in.str(); // summary: language, defs, flags
    (void)in.u32();
    (void)in.u8();
    for (int i = 0; i < 4; ++i) {
        (void)in.str(); // failure, words, docs, prose
    }
    const std::string_view stored = in.str();
    std::string scratch;
    std::string body(cache::decode_cold_block(stored, scratch));
    change(body);
    cache::ByteWriter tail;
    tail.str(cache::encode_cold_block(body));
    const std::string end = tail.take();
    cache::ByteWriter as_it_was;
    as_it_was.str(stored);
    return bytes.substr(0, bytes.size() - as_it_was.take().size()) + end;
}

// A bit that is wrong makes the hashes after it others: too many bytes or too few, never a
// digest that reads well. One no build has written is refused by itself.
TEST_F(DigestCodec, AWrongBitIsADamagedEntry) {
    const std::vector<DefDigest> digests{{.body = 1, .signature = 2, .shape = 3},
                                         {.body = 4, .signature = 4, .shape = 0}};
    const std::string bytes = encoded(digests);
    const std::size_t hashes = 3 * 8 + 8;
    const auto decoded = [](const std::string& entry) {
        cache::ByteReader in(entry, "digests");
        return cache::decode_extracted(in)->digests();
    };
    ASSERT_EQ(decoded(rewritten(bytes, [](std::string&) {})), digests);
    for (std::size_t def = 0; def < digests.size(); ++def) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            const auto damaged = rewritten(bytes, [&](std::string& body) {
                auto& bits = body.at(body.size() - hashes - digests.size() + def);
                bits = static_cast<char>(static_cast<unsigned char>(bits) ^ (1U << bit));
            });
            EXPECT_THROW((void)decoded(damaged), cache::CacheRejected)
                << "definition " << def << ", bit " << bit;
        }
    }
}

} // namespace
} // namespace ulsp::test
