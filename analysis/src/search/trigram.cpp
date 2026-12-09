#include "analysis/search/trigram.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <bit>

namespace ulsp::analysis::search {
namespace {

constexpr std::uint32_t kBlock = 128;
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
struct Shape {
    std::string norm;
    std::vector<bool> head;
};

Shape shape(std::string_view name) {
    Shape s;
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
        s.head.push_back(starts);
        prev = c;
    }
    return s;
}

void put_varint(std::vector<std::uint8_t>& out, std::uint32_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(v | 0x80U));
        v >>= 7U;
    }
    out.push_back(static_cast<std::uint8_t>(v));
}

std::uint32_t get_varint(const std::vector<std::uint8_t>& in, std::uint32_t& at) {
    std::uint32_t v = 0;
    for (unsigned shift = 0;; shift += 7) {
        const auto b = in[at++];
        v |= std::uint32_t{b & 0x7FU} << shift;
        if ((b & 0x80U) == 0) {
            return v;
        }
    }
}

} // namespace

// Walks one coded list in row order; advance() gallops by binary search over
// the block skips before decoding inside a block.
class TrigramIndex::Cursor {
public:
    explicit Cursor(const Postings& p) : p_(p) { load_block(0); }

    bool valid() const noexcept { return index_ < p_.count; }

    std::uint32_t value() const noexcept { return value_; }

    void next() {
        ++index_;
        if (!valid()) {
            return;
        }
        if (index_ % kBlock == 0) {
            load_block(index_ / kBlock);
        } else {
            value_ += get_varint(p_.bytes, offset_);
        }
    }

    void advance(std::uint32_t target) {
        if (!valid() || value_ >= target) {
            return;
        }
        const auto block = index_ / kBlock;
        const auto it =
            std::upper_bound(p_.skips.begin() + block + 1, p_.skips.end(), target,
                             [](std::uint32_t t, const Skip& s) { return t < s.first; });
        const auto target_block = static_cast<std::uint32_t>(it - p_.skips.begin()) - 1;
        if (target_block > block) {
            load_block(target_block);
        }
        while (valid() && value_ < target) {
            next();
        }
    }

private:
    void load_block(std::uint32_t b) {
        index_ = b * kBlock;
        value_ = p_.skips[b].first;
        offset_ = p_.skips[b].offset;
    }

    const Postings& p_;
    std::uint32_t index_ = 0;
    std::uint32_t value_ = 0;
    std::uint32_t offset_ = 0;
};

std::vector<std::uint32_t> TrigramIndex::name_tokens(std::string_view name) {
    const auto s = shape(name);
    const auto n = s.norm.size();
    std::vector<std::uint32_t> out;
    if (n == 0) {
        return out;
    }
    // next head after each position
    std::vector<std::size_t> next_head(n + 1, n);
    for (std::size_t i = n; i-- > 0;) {
        next_head[i] = i + 1 < n && s.head[i + 1] ? i + 1 : next_head[i + 1];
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
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

std::vector<std::uint32_t> TrigramIndex::query_tokens(std::string_view query) {
    const auto s = shape(query);
    const auto& q = s.norm;
    std::vector<std::uint32_t> out;
    if (q.size() == 1) {
        out.push_back(kUnigram | pack(0, 0, q[0]));
    } else if (q.size() == 2) {
        out.push_back(kBigram | pack(0, q[0], q[1]));
    }
    for (std::size_t i = 0; i + 2 < q.size(); ++i) {
        out.push_back(pack(q[i], q[i + 1], q[i + 2]));
    }
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

void TrigramIndex::add(std::uint32_t row, std::string_view name) {
    if (finished_) {
        throw core::InvariantError("search::TrigramIndex::add", "index already finished",
                                   "build a new index; a finished one is immutable");
    }
    for (const auto t : name_tokens(name)) {
        auto& list = raw_[t];
        if (list.empty() || list.back() < row) {
            list.push_back(row);
        }
    }
}

void TrigramIndex::finish() {
    for (auto& [token, rows] : raw_) {
        Postings p;
        p.count = static_cast<std::uint32_t>(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (i % kBlock == 0) {
                p.skips.push_back({rows[i], static_cast<std::uint32_t>(p.bytes.size())});
            } else {
                put_varint(p.bytes, rows[i] - rows[i - 1]);
            }
        }
        p.bytes.shrink_to_fit();
        postings_.emplace(token, std::move(p));
    }
    raw_ = {};
    finished_ = true;
}

const TrigramIndex::Postings* TrigramIndex::find(std::uint32_t token) const {
    const auto it = postings_.find(token);
    return it == postings_.end() ? nullptr : &it->second;
}

std::vector<std::uint32_t> TrigramIndex::all_of(std::string_view query, std::size_t limit) const {
    std::vector<const Postings*> lists;
    for (const auto t : query_tokens(query)) {
        const auto* p = find(t);
        if (p == nullptr) {
            return {};
        }
        lists.push_back(p);
    }
    if (lists.empty()) {
        return {};
    }
    std::ranges::sort(lists, {}, [](const Postings* p) { return p->count; });
    std::vector<std::uint32_t> out;
    for (Cursor c(*lists.front()); c.valid(); c.next()) {
        out.push_back(c.value());
    }
    for (std::size_t l = 1; l < lists.size() && !out.empty(); ++l) {
        Cursor c(*lists[l]);
        std::size_t kept = 0;
        for (const auto row : out) {
            c.advance(row);
            if (!c.valid()) {
                break;
            }
            if (c.value() == row) {
                out[kept++] = row;
            }
        }
        out.resize(kept);
    }
    if (out.size() > limit) {
        out.resize(limit);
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
        const auto* p = find(t);
        if (p == nullptr) {
            continue;
        }
        for (Cursor c(*p); c.valid(); c.next()) {
            auto& n = shared[c.value()];
            if (n < 255) {
                ++n;
            }
            if (n == min_shared) {
                out.push_back(c.value());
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
    std::vector<std::uint32_t> tokens;
    tokens.reserve(postings_.size());
    for (const auto& [token, p] : postings_) {
        tokens.push_back(token);
    }
    std::ranges::sort(tokens);
    out.varint(tokens.size());
    std::uint32_t previous = 0;
    for (const auto token : tokens) {
        const auto& p = postings_.at(token);
        out.varint(token - previous);
        previous = token;
        out.varint(p.count);
        for (std::size_t b = 0; b < p.skips.size(); ++b) {
            out.varint(p.skips[b].first - (b == 0 ? 0 : p.skips[b - 1].first));
            if (b != 0) {
                out.varint(p.skips[b].offset - p.skips[b - 1].offset);
            }
        }
        out.str(std::string_view(reinterpret_cast<const char*>(p.bytes.data()), p.bytes.size()));
    }
}

void TrigramIndex::load(BytesIn& in, std::size_t table_rows) {
    raw_.clear();
    postings_.clear();
    const auto tokens = in.count(4);
    postings_.reserve(tokens);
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
        Postings p;
        p.count = static_cast<std::uint32_t>(count);
        const auto blocks = (count + kBlock - 1) / kBlock;
        p.skips.resize(blocks);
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
            p.skips[b] = {static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(offset)};
        }
        const auto bytes = in.str();
        if (offset > bytes.size()) {
            in.fail("a trigram skip points past its postings");
        }
        std::uint64_t last = 0;
        for (std::size_t b = 0; b < p.skips.size(); ++b) {
            const auto& skip = p.skips[b];
            if (b != 0 && skip.first <= last) {
                in.fail("trigram posting rows are out of order");
            }
            last = skip.first;
            const auto end = b + 1 == p.skips.size() ? bytes.size() : p.skips[b + 1].offset;
            BytesIn gaps(bytes.substr(skip.offset, end - skip.offset), "search::trigram postings");
            const auto rows = std::min<std::uint64_t>(kBlock, count - b * kBlock);
            std::size_t encoded_size = 0;
            for (std::uint64_t row = 1; row < rows; ++row) {
                const auto delta = gaps.varint();
                if (delta == 0 || delta > 0xffffffffU - last || delta >= table_rows - last) {
                    gaps.fail("trigram posting row is out of order or past the symbol table");
                }
                last += delta;
                encoded_size += static_cast<std::size_t>((std::bit_width(delta) + 6) / 7);
            }
            gaps.expect_done();
            if (encoded_size != end - skip.offset) {
                gaps.fail("trigram posting gaps are not minimally encoded");
            }
        }
        p.bytes.assign(bytes.begin(), bytes.end());
        postings_.emplace(static_cast<std::uint32_t>(token), std::move(p));
    }
    finished_ = true;
}

std::size_t TrigramIndex::memory_bytes() const noexcept {
    std::size_t total = 0;
    for (const auto& [t, p] : postings_) {
        total += p.bytes.capacity() + p.skips.capacity() * sizeof(Skip) + sizeof(p);
    }
    return total;
}

} // namespace ulsp::analysis::search
