// Loading saved search postings: the loader proves every byte (a query then
// reads them unchecked) and keeps them as they are, eight gaps at a time where
// it can. Here against a plain decoder, one value at a time: generated lists,
// their tails at every length, and the same bytes damaged.
#include "analysis/search/bm25.hpp"
#include "analysis/search/prefix.hpp"
#include "analysis/search/symbol_search.hpp"
#include "analysis/search/trigram.hpp"
#include "analysis/support/bytes.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using ulsp::core::InvariantError;

constexpr std::uint32_t kBlock = 128; // rows per skip entry, as saved

/// Below `n`.
std::uint32_t draw(std::mt19937& rng, std::uint32_t n) {
    return static_cast<std::uint32_t>(rng() % n);
}

/// The next value, or nullopt where the bytes end or are longer than needed.
std::optional<std::uint64_t> plain(std::string_view bytes, std::size_t& at) {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < 5 && at < bytes.size(); ++i) {
        const auto byte = static_cast<std::uint8_t>(bytes[at++]);
        v |= std::uint64_t{byte & 0x7fU} << (7 * i);
        if (byte < 0x80U) {
            return byte == 0 && i != 0 ? std::nullopt : std::optional(v);
        }
    }
    return std::nullopt;
}

/// Mostly one-byte gaps, with runs long enough to be read in groups, some at
/// the edges of one and two bytes.
std::uint32_t gap(std::mt19937& rng, unsigned wide_in) {
    constexpr std::array<std::uint32_t, 5> edges{127, 128, 16383, 16384, 70000};
    return draw(rng, wide_in) == 0 ? edges.at(draw(rng, edges.size())) : 1 + draw(rng, 127);
}

struct TrigramList {
    std::vector<std::uint32_t> rows;
    std::string gaps;                 // the coded bytes of every block
    std::vector<std::size_t> offsets; // where each block starts
};

TrigramList trigram_list(std::mt19937& rng, std::size_t count, unsigned wide_in) {
    TrigramList list;
    std::uint32_t row = draw(rng, 5);
    BytesOut gaps;
    std::string all;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t step = i == 0 ? 0 : gap(rng, wide_in);
        row += step;
        list.rows.push_back(row);
        if (i % kBlock == 0) {
            all += std::exchange(gaps, BytesOut{}).take();
            list.offsets.push_back(all.size());
        } else {
            gaps.varint(step);
        }
    }
    list.gaps = all + gaps.take();
    return list;
}

/// One token's list as TrigramIndex::save writes it, around `gaps`.
std::string saved(const TrigramList& list, std::string_view gaps) {
    BytesOut out;
    out.varint(1);          // tokens
    out.varint(0x00616263); // "abc"
    out.varint(list.rows.size());
    for (std::size_t b = 0; b < list.offsets.size(); ++b) {
        out.varint(list.rows[b * kBlock] - (b == 0 ? 0 : list.rows[(b - 1) * kBlock]));
        if (b != 0) {
            out.varint(list.offsets[b] - list.offsets[b - 1]);
        }
    }
    out.str(gaps);
    return out.take();
}

/// Whether `gaps` is what the skips say: every block its rows, ascending and
/// below `table_rows`, each block ending where the next begins.
bool plain_verdict(const TrigramList& list, std::string_view gaps, std::size_t table_rows) {
    std::uint64_t last = 0;
    for (std::size_t b = 0; b < list.offsets.size(); ++b) {
        const std::uint64_t first = list.rows[b * kBlock];
        if (first >= table_rows || (b != 0 && first <= last)) {
            return false;
        }
        last = first;
        const auto end = b + 1 == list.offsets.size() ? gaps.size() : list.offsets[b + 1];
        std::size_t at = list.offsets[b];
        const auto rows = std::min<std::size_t>(kBlock, list.rows.size() - b * kBlock);
        for (std::size_t i = 1; i < rows; ++i) {
            const auto step = plain(gaps.substr(0, end), at);
            if (!step || *step == 0 || last + *step >= table_rows) {
                return false;
            }
            last += *step;
        }
        if (at != end) {
            return false;
        }
    }
    return true;
}

std::optional<std::string> loaded(const std::string& bytes, std::size_t table_rows) {
    // At its exact size on the heap: a read past the end is the sanitizer's.
    const std::vector<char> exact(bytes.begin(), bytes.end());
    BytesIn in({exact.data(), exact.size()}, "test trigrams");
    search::TrigramIndex index;
    try {
        index.load(in, table_rows);
        in.expect_done();
    } catch (const InvariantError&) {
        return std::nullopt;
    }
    BytesOut out;
    index.save(out);
    return out.take();
}

TEST(SearchLoad, TrigramPostingsOfEveryLengthComeBack) {
    std::mt19937 rng(11);
    for (std::size_t count = 1; count <= 300; ++count) {
        for (const unsigned wide_in : {1U, 9U, 1000000U}) {
            const auto list = trigram_list(rng, count, wide_in);
            const auto bytes = saved(list, list.gaps);
            const std::size_t rows = list.rows.back() + 1;
            EXPECT_EQ(loaded(bytes, rows), bytes) << count << " rows, wide 1 in " << wide_in;
            EXPECT_FALSE(loaded(bytes, rows - 1)) << "the last row is past the table";
            BytesIn in(bytes, "test trigrams");
            search::TrigramIndex index;
            index.load(in, rows);
            EXPECT_EQ(index.all_of("abc", count + 1), list.rows);
        }
    }
}

// What skip() steps over is what load() reads: whatever follows is found.
TEST(SearchLoad, SkippingTrigramsEndsWhereLoadingThemDoes) {
    for (std::uint32_t rows = 1; rows <= 300; ++rows) {
        search::TrigramIndex index;
        for (std::uint32_t r = 0; r < rows; ++r) {
            index.add(r * 3, r % 2 == 0 ? "parseConfig" : "configStore");
        }
        index.finish();
        BytesOut out;
        index.save(out);
        const auto bytes = out.take();
        BytesIn in(bytes, "test");
        search::TrigramIndex::skip(in);
        EXPECT_NO_THROW(in.expect_done()) << rows << " rows";
        BytesIn cut(std::string_view(bytes).substr(0, bytes.size() - 1), "test");
        EXPECT_THROW(search::TrigramIndex::skip(cut), InvariantError);
    }
}

TEST(SearchLoad, DamagedTrigramPostingsAreRefusedAsAPlainDecoderWould) {
    std::mt19937 rng(12);
    std::size_t refused = 0;
    std::size_t kept = 0;
    for (int i = 0; i < 20000; ++i) {
        const auto list = trigram_list(rng, 2 + rng() % 200, i % 2 == 0 ? 20 : 1000000);
        std::string gaps = list.gaps;
        constexpr std::array<std::uint8_t, 6> values{0x00, 0x01, 0x7f, 0x80, 0x81, 0xff};
        gaps[rng() % gaps.size()] = static_cast<char>(values.at(rng() % values.size()));
        const std::size_t table_rows = list.rows.back() + 1 + rng() % 200;
        const auto bytes = saved(list, gaps);
        const auto back = loaded(bytes, table_rows);
        ASSERT_EQ(back.has_value(), plain_verdict(list, gaps, table_rows)) << i;
        if (back) {
            EXPECT_EQ(*back, bytes);
        }
        ++(back ? kept : refused);
    }
    EXPECT_GT(refused, 1000U);
    EXPECT_GT(kept, 1000U);
}

struct Bm25Bytes {
    std::uint32_t rows = 0;
    std::string postings; // (gap, frequency) pairs of one term
    std::size_t count = 0;
    std::size_t said = 0;      // of the count, those whose doc comment has the term
    std::size_t commented = 0; // rows with a doc comment
};

std::string saved(const Bm25Bytes& term, std::string_view postings, std::size_t terms = 1) {
    BytesOut out;
    out.varint(terms);
    std::string bytes = out.take();
    for (std::size_t t = 0; t < terms; ++t) {
        BytesOut one;
        one.str("load");
        one.varint(term.count);
        one.varint(term.said);
        bytes += one.take();
        bytes += postings;
    }
    BytesOut tail;
    tail.varint(term.rows);
    tail.varint(std::min<std::size_t>(term.count, term.rows));
    tail.varint(term.commented);
    return bytes + tail.take();
}

std::optional<std::string> loaded_bm25(const std::string& bytes, std::size_t table_rows) {
    const std::vector<char> exact(bytes.begin(), bytes.end());
    BytesIn in({exact.data(), exact.size()}, "test BM25");
    search::Bm25Index index;
    try {
        index.load(in, table_rows);
        in.expect_done();
    } catch (const InvariantError&) {
        return std::nullopt;
    }
    BytesOut out;
    index.save(out);
    return out.take();
}

TEST(SearchLoad, DamagedBm25PostingsAreRefusedAsAPlainDecoderWould) {
    std::mt19937 rng(13);
    std::size_t refused = 0;
    std::size_t kept = 0;
    for (int i = 0; i < 4000; ++i) {
        Bm25Bytes term;
        term.count = 1 + rng() % 40;
        BytesOut out;
        std::uint32_t row = 0;
        for (std::size_t n = 0; n < term.count; ++n) {
            const auto step = n == 0 ? draw(rng, 3) : gap(rng, 100); // a wide gap is a big table
            row += step;
            out.varint(step);
            // Rare: a document this long makes load() tabulate 65,536 length norms.
            out.varint(rng() % 400 == 0 ? 0xffff : 1 + rng() % 9);
        }
        term.rows = row + 1;
        term.postings = out.take();
        const auto whole = saved(term, term.postings);
        ASSERT_EQ(loaded_bm25(whole, term.rows), whole);
        EXPECT_FALSE(loaded_bm25(whole, term.rows - 1)) << "rows the table does not have";

        std::string damaged = term.postings;
        constexpr std::array<std::uint8_t, 6> values{0x00, 0x01, 0x7f, 0x80, 0x81, 0xff};
        damaged[rng() % damaged.size()] = static_cast<char>(values.at(rng() % values.size()));
        std::size_t at = 0;
        std::uint64_t last = 0;
        bool ok = true;
        bool cut = false; // the damage runs the last number into what follows the term
        for (std::size_t n = 0; ok && n < term.count; ++n) {
            const auto step = plain(damaged, at);
            const auto frequency = step ? plain(damaged, at) : std::nullopt;
            cut = !frequency && at == damaged.size();
            ok = frequency && *frequency <= 0xffffU && last + *step < term.rows;
            last += ok ? *step : 0;
        }
        if (cut || (ok && at != damaged.size())) {
            continue; // the term ends late or early: what follows it is misread, not it
        }
        const auto bytes = saved(term, damaged);
        const auto back = loaded_bm25(bytes, term.rows);
        ASSERT_EQ(back.has_value(), ok) << i;
        if (back) {
            EXPECT_EQ(*back, bytes);
        }
        ++(back ? kept : refused);
    }
    EXPECT_GT(refused, 200U);
    EXPECT_GT(kept, 200U);
}

TEST(SearchLoad, ABm25TermSavedTwiceIsRefused) {
    Bm25Bytes term;
    term.rows = 2;
    term.count = 1;
    BytesOut out;
    out.varint(1);
    out.varint(3);
    const auto postings = out.take();
    EXPECT_TRUE(loaded_bm25(saved(term, postings), 2));
    EXPECT_FALSE(loaded_bm25(saved(term, postings, 2), 2));
}

TEST(SearchLoad, MoreDocCommentsThanRowsAreRefused) {
    Bm25Bytes term;
    term.rows = 2;
    term.count = 1;
    BytesOut out;
    out.varint(1);
    out.varint(3);
    const auto postings = out.take();
    term.said = 1;
    term.commented = 1;
    const auto most = saved(term, postings);
    EXPECT_EQ(loaded_bm25(most, 2), most);
    term.said = 2;
    EXPECT_FALSE(loaded_bm25(saved(term, postings), 2)) << "of a term";
    term.said = 1;
    term.commented = 2;
    EXPECT_FALSE(loaded_bm25(saved(term, postings), 2)) << "of the index";
}

// The length of a document is not saved: it is what its postings add up to.
TEST(SearchLoad, ALoadedBm25IndexScoresAsTheBuiltOne) {
    std::mt19937 rng(14);
    constexpr std::array<std::string_view, 6> words{"load", "config", "user", "token", "x", "file"};
    search::Bm25Index built;
    std::vector<std::uint32_t> rows;
    for (std::uint32_t row = 0; row < 3000; row += 1 + draw(rng, 3)) {
        std::string name;
        for (auto n = 1 + rng() % 4; n > 0; --n) {
            name += std::string(words.at(rng() % words.size())) + "_";
        }
        built.add(row, {.name = name, .qualified_name = {}, .path = "src/file.ts", .doc_head = {}});
        rows.push_back(row);
    }
    built.finish();
    BytesOut out;
    built.save(out);
    const auto bytes = out.take();
    BytesIn in(bytes, "test BM25");
    search::Bm25Index back;
    back.load(in, 4000);
    in.expect_done();
    const std::vector<std::string> terms{"load", "token", "x"};
    const auto want = built.score(terms, 50, rows);
    const auto got = back.score(terms, 50, rows);
    EXPECT_EQ(got.of, want.of);
    EXPECT_EQ(got.max, want.max);
    EXPECT_GT(want.max, 0.0F);
}

// Rows are 32 bits wherever a query reads them.
TEST(SearchLoad, ATrigramRowPast32BitsIsRefusedWhateverTheTableHolds) {
    constexpr std::size_t table_rows = std::size_t{1} << 33U;
    const auto bytes = [](std::uint32_t step) {
        BytesOut gap;
        gap.varint(step);
        TrigramList list;
        list.rows = {0xfffffff0U, 0};
        list.offsets = {0};
        return saved(list, gap.take());
    };
    EXPECT_TRUE(loaded(bytes(0x0f), table_rows));
    EXPECT_FALSE(loaded(bytes(0x10), table_rows));
    EXPECT_FALSE(loaded(bytes(0x100), table_rows));
}

// However much of the previous key an entry says it shares, an equal key is
// kept once: a few saved bytes each must not become a copy each.
TEST(SearchLoad, EqualPrefixKeysShareTheirBytes) {
    const std::string key(1000, 'a');
    constexpr std::uint32_t entries = 2000;
    BytesOut out;
    out.varint(entries);
    out.varint(0);
    out.str(key);
    out.varint(0);
    for (std::uint32_t row = 1; row < entries; ++row) {
        out.varint(key.size() - 1);
        out.str("a");
        out.varint(row);
    }
    const auto bytes = out.take();
    BytesIn in(bytes, "test prefixes");
    search::PrefixIndex index;
    index.load(in, entries);
    EXPECT_EQ(index.exact(key).size(), entries);
    EXPECT_LT(index.memory_bytes(), 100'000U);
}

// The names are read without the rest, so they alone must show that they are
// not all there: a lookup that finds nothing would look like an answer.
TEST(SearchLoad, SavedNamesMustCoverEveryLiveRow) {
    const index::SymbolTable empty;
    const auto nothing = search::SymbolSearch::save(empty);
    EXPECT_EQ(search::SymbolSearch::saved_names(empty, nothing).names.size(), 0U);

    index::SymbolTable table;
    table.add_file("a.py", test::extract("python", "def f():\n    pass\n"), "", {});
    ASSERT_EQ(table.live_count(), 1U);
    BytesOut size;
    size.pod(static_cast<std::uint64_t>(table.size()));
    size.pod(static_cast<std::uint64_t>(table.live_count()));
    const auto short_of_one = size.take() + nothing.substr(2 * sizeof(std::uint64_t));
    EXPECT_THROW(search::SymbolSearch::saved_names(table, short_of_one),
                 ulsp::core::InvariantError);
    EXPECT_THROW(search::SymbolSearch(table, short_of_one), ulsp::core::InvariantError);
}

} // namespace
