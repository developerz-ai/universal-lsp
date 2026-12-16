#include "analysis/search/trigram.hpp"

#include "engine/core/error.hpp"
#include "posting_bytes.hpp"
#include "trigram_cursor.hpp"

#include <algorithm>
#include <array>
#include <memory_resource>
#include <string>

namespace ulsp::analysis::search {
namespace {

// Token kinds in the top byte: a short token never equals a trigram.
constexpr std::uint32_t kUnigram = 1U << 24U;
constexpr std::uint32_t kBigram = 2U << 24U;

bool lower(char c) {
    return c >= 'a' && c <= 'z';
}

bool upper(char c) {
    return c >= 'A' && c <= 'Z';
}

bool digit(char c) {
    return c >= '0' && c <= '9';
}

std::uint32_t pack(char a, char b, char c) {
    return (std::uint32_t{static_cast<std::uint8_t>(a)} << 16U) |
           (std::uint32_t{static_cast<std::uint8_t>(b)} << 8U) | static_cast<std::uint8_t>(c);
}

// Normalized (lowercase alnum) spelling and which positions start a segment.
// The strings live in a caller's stack arena: indexing a million names must
// not be a million trips to the heap.
struct Shape {
    explicit Shape(std::pmr::memory_resource* arena) : norm(arena), head(arena) {}

    std::pmr::string norm;
    std::pmr::vector<std::uint8_t> head;
};

void shape(std::string_view name, Shape& s) {
    s.norm.reserve(name.size());
    s.head.reserve(name.size());
    char prev = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (!(lower(c) || upper(c) || digit(c))) {
            prev = 0;
            continue;
        }
        const bool starts = prev == 0 || (upper(c) && lower(prev)) || (digit(c) != digit(prev)) ||
                            (upper(c) && upper(prev) && i + 1 < name.size() && lower(name[i + 1]));
        s.norm += upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
        s.head.push_back(starts ? 1 : 0);
        prev = c;
    }
}

void sort_unique(std::pmr::vector<std::uint32_t>& tokens) {
    std::ranges::sort(tokens);
    const auto dup = std::ranges::unique(tokens);
    tokens.erase(dup.begin(), dup.end());
}

void put_varint(std::vector<std::uint8_t>& out, std::uint32_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(v | 0x80U));
        v >>= 7U;
    }
    out.push_back(static_cast<std::uint8_t>(v));
}

// The name's tokens as add() indexes them, in no order and with repeats:
// add() takes a row once per token anyway, and sorting sixty tokens per name
// was a fifth of building the index.
void tokens_of_name(std::string_view name, std::pmr::memory_resource* arena,
                    std::pmr::vector<std::uint32_t>& out) {
    Shape s(arena);
    shape(name, s);
    const auto n = s.norm.size();
    if (n == 0) {
        return;
    }
    // next head after each position
    std::pmr::vector<std::size_t> next_head(n + 1, n, arena);
    for (std::size_t i = n; i-- > 0;) {
        next_head[i] = i + 1 < n && s.head[i + 1] != 0 ? i + 1 : next_head[i + 1];
    }
    auto successors = [&](std::size_t i) {
        std::array<std::size_t, 2> next{n, n};
        if (i + 1 < n) {
            next[0] = i + 1;
        }
        if (next_head[i] < n && next_head[i] != i + 1) {
            next[1] = next_head[i];
        }
        return next;
    };
    out.reserve(4 * n + 3);
    for (std::size_t i = 0; i < n; ++i) {
        for (const auto j : successors(i)) {
            if (j >= n) {
                continue;
            }
            for (const auto k : successors(j)) {
                if (k < n) {
                    out.push_back(pack(s.norm[i], s.norm[j], s.norm[k]));
                }
            }
        }
    }
    out.push_back(kUnigram | pack(0, 0, s.norm[0]));
    if (n >= 2) {
        out.push_back(kBigram | pack(0, s.norm[0], s.norm[1]));
    }
    if (const auto h = next_head[0]; h < n) {
        out.push_back(kBigram | pack(0, s.norm[0], s.norm[h]));
    }
}

// Room for the scratch of a name of ~75 characters; longer ones spill to the heap.
constexpr std::size_t kScratchBytes = 2048;

} // namespace

std::vector<std::uint32_t> TrigramIndex::name_tokens(std::string_view name) {
    std::array<std::byte, kScratchBytes> stack;
    std::pmr::monotonic_buffer_resource arena(stack.data(), stack.size());
    std::pmr::vector<std::uint32_t> tokens(&arena);
    tokens_of_name(name, &arena, tokens);
    sort_unique(tokens);
    return {tokens.begin(), tokens.end()};
}

std::vector<std::uint32_t> TrigramIndex::query_tokens(std::string_view query) {
    std::array<std::byte, kScratchBytes> stack;
    std::pmr::monotonic_buffer_resource arena(stack.data(), stack.size());
    Shape s(&arena);
    shape(query, s);
    const auto& q = s.norm;
    std::pmr::vector<std::uint32_t> out(&arena);
    if (q.size() == 1) {
        out.push_back(kUnigram | pack(0, 0, q[0]));
    } else if (q.size() == 2) {
        out.push_back(kBigram | pack(0, q[0], q[1]));
    }
    for (std::size_t i = 0; i + 2 < q.size(); ++i) {
        out.push_back(pack(q[i], q[i + 1], q[i + 2]));
    }
    sort_unique(out);
    return {out.begin(), out.end()};
}

void TrigramIndex::add(std::uint32_t row, std::string_view name) {
    if (finished_) {
        throw core::InvariantError("search::TrigramIndex::add", "index already finished",
                                   "build a new index; a finished one is immutable");
    }
    std::array<std::byte, kScratchBytes> stack;
    std::pmr::monotonic_buffer_resource arena(stack.data(), stack.size());
    std::pmr::vector<std::uint32_t> tokens(&arena);
    tokens_of_name(name, &arena, tokens);
    for (const auto t : tokens) {
        auto& list = building_[t];
        if (list.count != 0 && list.last >= row) {
            continue; // rows come in increasing order; the same row twice counts once
        }
        if (list.count % kBlock == 0) {
            list.skips.push_back({row, static_cast<std::uint32_t>(list.bytes.size())});
        } else {
            put_varint(list.bytes, row - list.last);
        }
        list.last = row;
        ++list.count;
    }
}

void TrigramIndex::append(std::uint32_t token, std::uint32_t count, std::span<const Skip> skips,
                          std::string_view bytes) {
    tokens_.push_back(token);
    counts_.push_back(count);
    skips_.insert(skips_.end(), skips.begin(), skips.end());
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    skip_at_.push_back(static_cast<std::uint32_t>(skips_.size()));
    byte_at_.push_back(bytes_.size());
}

void TrigramIndex::finish() {
    std::vector<std::uint32_t> tokens;
    tokens.reserve(building_.size());
    std::size_t skips = 0;
    std::size_t bytes = 0;
    for (const auto& [token, list] : building_) {
        tokens.push_back(token);
        skips += list.skips.size();
        bytes += list.bytes.size();
    }
    std::ranges::sort(tokens);
    tokens_.reserve(tokens.size());
    counts_.reserve(tokens.size());
    skip_at_.reserve(tokens.size() + 1);
    byte_at_.reserve(tokens.size() + 1);
    skips_.reserve(skips);
    bytes_.reserve(bytes);
    for (const auto token : tokens) {
        auto& list = building_.at(token);
        append(token, list.count, list.skips,
               {reinterpret_cast<const char*>(list.bytes.data()), list.bytes.size()});
        list = {}; // the arenas grow as the lists go: the peak is one copy, not two
    }
    building_ = {};
    finished_ = true;
}

TrigramIndex::List TrigramIndex::find(std::uint32_t token) const {
    const auto it = std::ranges::lower_bound(tokens_, token);
    if (it == tokens_.end() || *it != token) {
        return {};
    }
    const auto i = static_cast<std::size_t>(it - tokens_.begin());
    return {skips_.data() + skip_at_[i], bytes_.data() + byte_at_[i], counts_[i]};
}

std::vector<std::uint32_t> TrigramIndex::all_of(std::string_view query, std::size_t limit) const {
    std::vector<List> lists;
    for (const auto t : query_tokens(query)) {
        const auto list = find(t);
        if (list.count == 0) {
            return {};
        }
        lists.push_back(list);
    }
    if (lists.empty() || limit == 0) {
        return {};
    }
    std::ranges::sort(lists, {}, [](const List& l) { return l.count; });
    std::vector<Cursor> cursors(lists.begin(), lists.end());
    // Leapfrog: the shortest list proposes a row, every other list advances
    // to it; the first that overshoots sends the leader forward to its row.
    auto& lead = cursors.front();
    std::vector<std::uint32_t> out;
    while (lead.valid()) {
        const auto row = lead.value();
        bool everywhere = true;
        for (std::size_t i = 1; i < cursors.size(); ++i) {
            auto& c = cursors[i];
            c.advance(row);
            if (!c.valid()) {
                return out;
            }
            if (c.value() != row) {
                lead.advance(c.value());
                everywhere = false;
                break;
            }
        }
        if (everywhere) {
            out.push_back(row);
            if (out.size() == limit) {
                break;
            }
            lead.next();
        }
    }
    return out;
}

std::vector<std::uint32_t> TrigramIndex::some_of(std::string_view query, std::size_t min_shared,
                                                 std::uint32_t rows, std::size_t limit) const {
    // A dense counter beats a hash map here: list lengths, not candidates,
    // bound the work, and one byte per row is a single cheap allocation.
    std::vector<std::uint8_t> shared(rows, 0);
    std::vector<std::uint32_t> out;
    for (const auto t : query_tokens(query)) {
        const auto list = find(t);
        for (Cursor c(list); c.valid(); c.next_block()) {
            for (const auto row : c.rest()) {
                auto& n = shared[row];
                if (n < 255) {
                    ++n;
                }
                if (n == min_shared) {
                    out.push_back(row);
                }
            }
        }
    }
    if (out.size() > limit) {
        // Keep the rows sharing the most trigrams: bucket by count (a byte),
        // linear, then highest buckets first.
        std::array<std::vector<std::uint32_t>, 256> buckets;
        for (const auto r : out) {
            buckets.at(shared[r]).push_back(r);
        }
        out.clear();
        for (auto b = buckets.size(); b-- > 0 && out.size() < limit;) {
            for (const auto r : buckets.at(b)) {
                if (out.size() == limit) {
                    break;
                }
                out.push_back(r);
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

// Saved as varints: tokens ascending as gaps; per token its count, then one
// skip per started block of kBlock rows — the first row as a gap from the
// previous block's, the byte offset (none for block 0, always 0) as a gap —
// then the coded gaps. Most tokens have a few rows: fixed-width headers and
// skips were over a third of the index.
void TrigramIndex::save(BytesOut& out) const {
    if (!finished_) {
        throw core::InvariantError("search::TrigramIndex::save", "the index is not finished",
                                   "finish() before saving");
    }
    out.varint(tokens_.size());
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < tokens_.size(); ++i) {
        out.varint(tokens_[i] - previous);
        previous = tokens_[i];
        out.varint(counts_[i]);
        const std::span skips(skips_.data() + skip_at_[i], skip_at_[i + 1] - skip_at_[i]);
        for (std::size_t b = 0; b < skips.size(); ++b) {
            out.varint(skips[b].first - (b == 0 ? 0 : skips[b - 1].first));
            if (b != 0) {
                out.varint(skips[b].offset - skips[b - 1].offset);
            }
        }
        out.str({reinterpret_cast<const char*>(bytes_.data()) + byte_at_[i],
                 static_cast<std::size_t>(byte_at_[i + 1] - byte_at_[i])});
    }
}

void TrigramIndex::skip(BytesIn& in) {
    const auto tokens = in.count(4);
    for (std::size_t t = 0; t < tokens; ++t) {
        in.varint(); // the token
        const auto count = in.varint();
        if (count == 0 || count > 0xffffffffU) {
            in.fail("trigram token " + std::to_string(t) + " has " + std::to_string(count) +
                    " rows");
        }
        const auto blocks = (count + kBlock - 1) / kBlock;
        for (std::uint64_t v = 1; v < 2 * blocks; ++v) { // the first skip has no offset
            in.varint();
        }
        in.str();
    }
}

void TrigramIndex::load(BytesIn& in, std::size_t table_rows) {
    *this = TrigramIndex{};
    table_rows = row_limit(table_rows);
    const auto tokens = in.count(4);
    tokens_.reserve(tokens);
    counts_.reserve(tokens);
    skip_at_.reserve(tokens + 1);
    byte_at_.reserve(tokens + 1);
    std::vector<Skip> skips;
    std::uint64_t token = 0;
    for (std::uint64_t t = 0; t < tokens; ++t) {
        const auto gap = in.varint();
        const auto count = in.varint();
        if ((t != 0 && gap == 0) || gap > 0xffffffffU - token || count == 0 || count > table_rows ||
            count > 0xffffffffU) {
            in.fail("trigram token " + std::to_string(t) + " is out of order or has " +
                    std::to_string(count) + " rows");
        }
        token += gap;
        const auto blocks = (count + kBlock - 1) / kBlock;
        skips.resize(blocks);
        std::uint64_t first = 0;
        std::uint64_t offset = 0;
        for (std::uint64_t b = 0; b < blocks; ++b) {
            const auto first_gap = in.varint();
            const auto offset_gap = b == 0 ? 0 : in.varint();
            if (first_gap > 0xffffffffU - first || offset_gap > 0xffffffffU - offset) {
                in.fail("a trigram skip does not fit 32 bits");
            }
            first += first_gap;
            offset += offset_gap;
            if (first >= table_rows) {
                in.fail("a trigram skip points past the symbol table");
            }
            skips[b] = {static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(offset)};
        }
        const auto bytes = in.str();
        if (offset > bytes.size()) {
            in.fail("a trigram skip points past its postings");
        }
        // Every block must hold exactly its rows' gaps: ascending rows inside
        // the table, each gap in its shortest coding, no byte left over. The
        // cursor then decodes these bytes with no checks at all.
        std::uint64_t last = 0;
        for (std::size_t b = 0; b < skips.size(); ++b) {
            if (b != 0 && skips[b].first <= last) {
                in.fail("trigram posting rows are out of order");
            }
            last = skips[b].first;
            const auto* p = reinterpret_cast<const std::uint8_t*>(bytes.data()) + skips[b].offset;
            const auto* end = reinterpret_cast<const std::uint8_t*>(bytes.data()) +
                              (b + 1 == skips.size() ? bytes.size() : skips[b + 1].offset);
            const auto rows = std::min<std::uint64_t>(kBlock, count - b * kBlock);
            for (std::uint64_t gaps = rows - 1; gaps != 0;) {
                if (const auto sum = skip_small_gaps(p, end, gaps); sum != 0) {
                    if (sum >= table_rows - last) {
                        in.fail("a trigram posting row is past the symbol table");
                    }
                    last += sum;
                    continue;
                }
                std::uint64_t delta = 0;
                if (!read_posting(p, end, delta) || delta == 0 || delta >= table_rows - last) {
                    in.fail("trigram posting row is truncated, out of order, past the symbol "
                            "table or not minimally encoded");
                }
                last += delta;
                --gaps;
            }
            if (p != end) {
                in.fail("trailing bytes after a block of trigram postings");
            }
        }
        append(static_cast<std::uint32_t>(token), static_cast<std::uint32_t>(count), skips, bytes);
    }
    finished_ = true;
}

std::size_t TrigramIndex::memory_bytes() const noexcept {
    return tokens_.capacity() * sizeof(std::uint32_t) + counts_.capacity() * sizeof(std::uint32_t) +
           skip_at_.capacity() * sizeof(std::uint32_t) +
           byte_at_.capacity() * sizeof(std::uint64_t) + skips_.capacity() * sizeof(Skip) +
           bytes_.capacity();
}

} // namespace ulsp::analysis::search
