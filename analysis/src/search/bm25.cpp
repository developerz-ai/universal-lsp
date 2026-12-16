#include "analysis/search/bm25.hpp"

#include "analysis/search/query_parse.hpp"
#include "engine/core/error.hpp"
#include "posting_bytes.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace ulsp::analysis::search {
namespace {

constexpr double kK1 = 1.2;
constexpr double kB = 0.75;
// How much a name subword counts against a path segment or a doc word: the
// name is what the symbol IS; the rest is context.
constexpr std::uint16_t kNameWeight = 3;

void put_varint(std::vector<std::uint8_t>& out, std::uint32_t v) {
    while (v >= 0x80U) {
        out.push_back(static_cast<std::uint8_t>(v | 0x80U));
        v >>= 7U;
    }
    out.push_back(static_cast<std::uint8_t>(v));
}

// Unchecked: the bytes were written by add() or validated by load().
std::uint32_t get_varint(const std::uint8_t*& p) {
    std::uint32_t v = *p++;
    if (v >= 0x80U) [[unlikely]] {
        v &= 0x7fU;
        for (unsigned shift = 7;; shift += 7) {
            const std::uint32_t byte = *p++;
            v |= (byte & 0x7fU) << shift;
            if (byte < 0x80U) {
                break;
            }
        }
    }
    return v;
}

// One score per row, zero between queries. Per thread: searches run
// concurrently on one index, and a fresh array per query would cost a page
// fault per 4 KB of rows touched.
std::vector<float>& accumulator() {
    thread_local std::vector<float> scores;
    return scores;
}

// A thread keeps its accumulator between queries up to this many rows (8 MB).
// Past it the array goes back after each query: a worker that once searched
// a ten-million-row workspace must not hold 40 MB for good.
constexpr std::size_t kKeptRows = std::size_t{1} << 21U;

// A symbol has a handful of distinct terms, found again by a scan. Past this
// many (a path of hundreds of segments) they are found through a map.
constexpr std::size_t kScannedTerms = 16;

// A term's contribution depends on (frequency, length) only, and both are
// small numbers: one division per distinct pair, not one per posting.
class Contributions {
public:
    Contributions(double idf, const std::vector<double>& length_norm)
        : idf_(idf), length_norm_(length_norm) {
        cache_.fill(0.0F);
    }

    float of(std::uint32_t tf, std::uint16_t length) {
        if (tf >= kFrequencies || length >= kLengths) {
            return compute(tf, length);
        }
        auto& cached = cache_[tf * kLengths + length];
        if (cached == 0.0F) {
            cached = compute(tf, length); // never 0: idf and tf are positive
        }
        return cached;
    }

private:
    static constexpr std::size_t kFrequencies = 16;
    static constexpr std::size_t kLengths = 64;

    float compute(std::uint32_t frequency, std::uint16_t length) const {
        const double tf = frequency;
        return static_cast<float>(idf_ * tf * (kK1 + 1) / (tf + length_norm_[length]));
    }

    double idf_;
    const std::vector<double>& length_norm_;
    std::array<float, kFrequencies * kLengths> cache_;
};

} // namespace

void Bm25Index::add(std::uint32_t row, const Bm25Doc& doc) {
    // (term slot, frequency): distinct, in first-seen order — the order new
    // terms enter the index, and so the order they are saved in.
    std::vector<std::pair<std::uint32_t, std::uint16_t>> tf;
    FlatMap<std::uint32_t, std::uint32_t> where; // slot -> index in tf, once tf is long
    std::uint16_t length = 0;
    auto bump = [&](std::uint32_t slot, std::uint16_t weight) {
        length = static_cast<std::uint16_t>(length + weight);
        std::size_t at = tf.size();
        if (tf.size() <= kScannedTerms) {
            at = static_cast<std::size_t>(
                std::ranges::find(tf, slot, [](const auto& e) { return e.first; }) - tf.begin());
        } else {
            if (where.empty()) {
                for (std::uint32_t i = 0; i < tf.size(); ++i) {
                    where.emplace(tf[i].first, i);
                }
            }
            at = where.try_emplace(slot, static_cast<std::uint32_t>(tf.size())).first->second;
        }
        if (at == tf.size()) {
            tf.emplace_back(slot, weight);
        } else {
            tf[at].second = static_cast<std::uint16_t>(tf[at].second + weight);
        }
    };
    auto slot_of = [&](std::string term) {
        auto it = postings_.find(term);
        if (it == postings_.end()) {
            it = postings_.try_emplace(std::move(term)).first;
        }
        return static_cast<std::uint32_t>(it - postings_.begin());
    };
    auto count = [&](std::string_view text, std::uint16_t weight) {
        for (const auto& w : split_identifier(text)) {
            bump(slot_of(stem(w)), weight);
        }
    };
    count(doc.name, kNameWeight);
    const auto cut =
        doc.qualified_name.size() - std::min(doc.qualified_name.size(), doc.name.size());
    count(doc.qualified_name.substr(0, cut), 1);
    // Every symbol of a file has the file's path: its terms are split and
    // stemmed once per file, not once per symbol.
    if (path_terms_.empty() || doc.path != path_) {
        path_ = doc.path;
        path_terms_.clear();
        const auto dot = doc.path.rfind('.');
        for (const auto& w : split_identifier(
                 doc.path.substr(0, dot == std::string_view::npos ? doc.path.size() : dot))) {
            path_terms_.push_back(slot_of(stem(w)));
        }
    }
    for (const auto slot : path_terms_) {
        bump(slot, 1);
    }
    count(doc.doc_head, 1);
    for (const auto& [slot, n] : tf) {
        auto& list = (postings_.begin() + slot)->second;
        put_varint(list.bytes, row - list.last);
        put_varint(list.bytes, n);
        list.last = row;
        ++list.count;
    }
    if (length_.size() <= row) {
        length_.resize(row + 1, 0);
    }
    length_[row] = length;
    ++docs_;
}

// A document's length is the sum of its terms' frequencies (add()), so the
// lengths are not saved: load() sums them back from the postings.
void Bm25Index::save(BytesOut& out) const {
    out.varint(postings_.size());
    for (const auto& [term, list] : postings_) {
        out.str(term);
        // Rows ascend within a term: each as its gap from the previous one.
        out.varint(list.count);
        const auto* p = list.bytes.data();
        for (std::uint32_t i = 0; i < list.count; ++i) {
            out.varint(get_varint(p)); // the gap
            out.varint(get_varint(p)); // the frequency
        }
    }
    out.varint(length_.size());
    out.varint(docs_);
}

void Bm25Index::load(BytesIn& in, std::size_t table_rows) {
    table_rows = row_limit(table_rows);
    postings_.clear();
    const auto terms = in.count(2);
    postings_.reserve(terms);
    length_.assign(table_rows, 0);
    std::uint64_t past_highest = 0; // one past the highest row any posting names
    for (std::uint64_t t = 0; t < terms; ++t) {
        std::string term(in.str());
        const auto count = in.count(2); // a posting takes at least two bytes: count is bounded
        const auto saved = in.rest();
        const auto* const begin = reinterpret_cast<const std::uint8_t*>(saved.data());
        const auto* const end = begin + saved.size();
        const auto* p = begin;
        std::uint64_t row = 0;
        for (std::uint64_t i = 0; i < count; ++i) {
            std::uint64_t gap = 0;
            std::uint64_t tf = 0;
            if (!read_posting(p, end, gap) || !read_posting(p, end, tf) ||
                gap >= table_rows - row || tf > 0xffffU) {
                in.fail("a BM25 posting of '" + term + "' does not fit (row " +
                        std::to_string(row) + " + " + std::to_string(gap) + ", tf " +
                        std::to_string(tf) + ") or is not minimally encoded");
            }
            row += gap;
            length_[row] = static_cast<std::uint16_t>(length_[row] + tf); // as add() sums
        }
        in.skip(static_cast<std::size_t>(p - begin));
        if (count != 0) {
            past_highest = std::max(past_highest, row + 1);
        }
        List list;
        list.bytes.assign(begin, p);
        list.count = static_cast<std::uint32_t>(count);
        list.last = static_cast<std::uint32_t>(row);
        if (!postings_.emplace(std::move(term), std::move(list)).second) {
            in.fail("a BM25 term is saved twice");
        }
    }
    const auto rows = in.varint();
    const auto docs = in.varint();
    if (rows > table_rows || rows > 0xffffffffU || docs > rows) {
        in.fail(std::to_string(docs) + " BM25 documents in " + std::to_string(rows) + " rows");
    }
    if (past_highest > rows) {
        in.fail("a BM25 posting names row " + std::to_string(past_highest - 1) + " of " +
                std::to_string(rows));
    }
    docs_ = static_cast<std::uint32_t>(docs);
    length_.resize(rows);
    freeze();
}

void Bm25Index::finish() {
    for (auto& [term, list] : postings_) {
        list.bytes.shrink_to_fit();
    }
    path_ = {};
    path_terms_ = {};
    freeze();
}

void Bm25Index::freeze() {
    total_length_ = 0;
    std::uint16_t longest = 0;
    for (const auto length : length_) {
        total_length_ += length;
        longest = std::max(longest, length);
    }
    length_norm_.clear();
    if (docs_ == 0) {
        return;
    }
    const double avg = total_length_ / docs_;
    length_norm_.reserve(std::size_t{longest} + 1);
    for (std::uint32_t dl = 0; dl <= longest; ++dl) {
        length_norm_.push_back(kK1 * (1 - kB + kB * dl / avg));
    }
}

Bm25Index::Scores Bm25Index::score(std::span<const std::string> terms, std::size_t k,
                                   std::span<const std::uint32_t> rows) const {
    Scores out;
    out.of.assign(rows.size(), 0.0F);
    if (docs_ == 0) {
        return out;
    }
    if (length_norm_.empty()) {
        throw core::InvariantError("search::Bm25Index::score", "the index is not finished",
                                   "finish() before scoring");
    }
    std::vector<const List*> lists;
    std::vector<std::string_view> seen;
    for (const auto& term : terms) {
        if (std::ranges::find(seen, term) != seen.end()) {
            continue;
        }
        seen.emplace_back(term);
        const auto it = postings_.find(term);
        // A term in most symbols (`src`, `get`) carries almost no signal and
        // would dominate the cost: skip it.
        if (it != postings_.end() && !(it->second.count > docs_ / 2.0 && docs_ > 20)) {
            lists.push_back(&it->second);
        }
    }
    if (lists.empty()) {
        return out; // no term matched: nothing to add up, and no accumulator to size
    }
    out.best.reserve(std::min(k, length_.size()));
    auto& total = accumulator();
    if (total.size() < length_.size()) {
        total.resize(length_.size(), 0.0F);
    }
    // Nothing below allocates: the accumulator is left all zero whatever happens.
    for (const auto* list : lists) {
        const auto df = static_cast<double>(list->count);
        Contributions contribution(std::log(1.0 + (docs_ - df + 0.5) / (df + 0.5)), length_norm_);
        const auto* p = list->bytes.data();
        std::uint32_t row = 0;
        for (std::uint32_t i = 0; i < list->count; ++i) {
            row += get_varint(p);
            total[row] += contribution.of(get_varint(p), length_[row]);
        }
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        out.of[i] = rows[i] < length_.size() ? total[rows[i]] : 0.0F;
    }
    // Second walk: each scored row once (it is zeroed as it is taken) through
    // a heap of the k best so far, worst on top.
    const auto better = [](const Hit& a, const Hit& b) {
        return a.score != b.score ? a.score > b.score : a.row > b.row;
    };
    for (const auto* list : lists) {
        const auto* p = list->bytes.data();
        std::uint32_t row = 0;
        for (std::uint32_t i = 0; i < list->count; ++i) {
            row += get_varint(p);
            get_varint(p);
            const Hit hit{row, total[row]};
            if (hit.score == 0.0F) {
                continue;
            }
            total[row] = 0.0F;
            out.max = std::max(out.max, hit.score);
            if (out.best.size() < k) {
                out.best.push_back(hit);
                std::ranges::push_heap(out.best, better);
            } else if (k != 0 && better(hit, out.best.front())) {
                std::ranges::pop_heap(out.best, better);
                out.best.back() = hit;
                std::ranges::push_heap(out.best, better);
            }
        }
    }
    std::ranges::sort_heap(out.best, better);
    if (total.capacity() > kKeptRows) {
        std::vector<float>{}.swap(total); // `= {}` would empty it and keep the storage
    }
    return out;
}

std::size_t Bm25Index::scratch_bytes() noexcept {
    return accumulator().capacity() * sizeof(float);
}

} // namespace ulsp::analysis::search
