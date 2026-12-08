#include "analysis/search/bm25.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <cmath>

namespace ulsp::analysis::search {
namespace {

constexpr double kK1 = 1.2;
constexpr double kB = 0.75;
// How much a name subword counts against a path segment or a doc word: the
// name is what the symbol IS; the rest is context.
constexpr std::uint16_t kNameWeight = 3;

} // namespace

void Bm25Index::add(std::uint32_t row, const Bm25Doc& doc) {
    StringMap<std::uint16_t> tf;
    std::uint16_t length = 0;
    auto count = [&](std::string_view text, std::uint16_t weight) {
        for (const auto& w : split_identifier(text)) {
            tf[stem(w)] = static_cast<std::uint16_t>(tf[stem(w)] + weight);
            length = static_cast<std::uint16_t>(length + weight);
        }
    };
    count(doc.name, kNameWeight);
    const auto cut =
        doc.qualified_name.size() - std::min(doc.qualified_name.size(), doc.name.size());
    count(doc.qualified_name.substr(0, cut), 1);
    const auto dot = doc.path.rfind('.');
    count(doc.path.substr(0, dot == std::string_view::npos ? doc.path.size() : dot), 1);
    count(doc.doc_head, 1);
    for (auto& [term, n] : tf) {
        postings_[term].push_back({row, n});
    }
    if (length_.size() <= row) {
        length_.resize(row + 1, 0);
    }
    length_[row] = length;
    total_length_ += length;
    ++docs_;
}

void Bm25Index::save(BytesOut& out) const {
    out.pod(static_cast<std::uint32_t>(postings_.size()));
    for (const auto& [term, list] : postings_) {
        out.str(term);
        // Rows ascend within a term: each as its gap from the previous one.
        out.pod(static_cast<std::uint32_t>(list.size()));
        std::uint32_t previous = 0;
        for (const auto& p : list) {
            out.varint(p.row - previous);
            out.varint(p.tf);
            previous = p.row;
        }
    }
    out.pods(length_);
    out.pod(total_length_);
    out.pod(docs_);
}

void Bm25Index::load(BytesIn& in) {
    postings_.clear();
    const auto terms = in.pod<std::uint32_t>();
    postings_.reserve(terms);
    for (std::uint32_t t = 0; t < terms; ++t) {
        std::string term(in.str());
        const auto count = in.pod<std::uint32_t>();
        std::vector<Posting> list;
        std::uint64_t row = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto gap = in.varint(); // a posting takes at least two bytes: count is bounded
            const auto tf = in.varint();
            if (gap > 0xffffffffU - row || tf > 0xffffU) {
                in.fail("a BM25 posting of '" + term + "' does not fit (row " +
                        std::to_string(row) + " + " + std::to_string(gap) + ", tf " +
                        std::to_string(tf) + ")");
            }
            row += gap;
            list.push_back({static_cast<std::uint32_t>(row), static_cast<std::uint16_t>(tf)});
        }
        postings_.emplace(std::move(term), std::move(list));
    }
    length_ = in.pods<std::uint16_t>();
    total_length_ = in.pod<double>();
    docs_ = in.pod<std::uint32_t>();
    for (const auto& [term, list] : postings_) {
        for (const auto& p : list) {
            if (p.row >= length_.size()) {
                in.fail("a BM25 posting names row " + std::to_string(p.row) + " of " +
                        std::to_string(length_.size()));
            }
        }
    }
}

void Bm25Index::finish() {
    for (auto& [term, list] : postings_) {
        list.shrink_to_fit();
    }
}

FlatMap<std::uint32_t, float> Bm25Index::score(std::span<const std::string> terms) const {
    FlatMap<std::uint32_t, float> out;
    if (docs_ == 0) {
        return out;
    }
    const double avg = total_length_ / docs_;
    std::vector<std::string_view> seen;
    for (const auto& term : terms) {
        if (std::ranges::find(seen, term) != seen.end()) {
            continue;
        }
        seen.emplace_back(term);
        const auto it = postings_.find(term);
        if (it == postings_.end()) {
            continue;
        }
        const auto df = static_cast<double>(it->second.size());
        // A term in most symbols (`src`, `get`) carries almost no signal and
        // would dominate the cost: skip it.
        if (df > docs_ / 2.0 && docs_ > 20) {
            continue;
        }
        const double idf = std::log(1.0 + (docs_ - df + 0.5) / (df + 0.5));
        for (const auto& p : it->second) {
            const double dl = length_[p.row];
            const double tf = p.tf;
            out[p.row] +=
                static_cast<float>(idf * tf * (kK1 + 1) / (tf + kK1 * (1 - kB + kB * dl / avg)));
        }
    }
    return out;
}

} // namespace ulsp::analysis::search
