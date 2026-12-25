#include "analysis/index/doc_heads.hpp"

#include "analysis/extract/doc_text.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::index {
namespace {

// The first sentence-ish of a doc comment, comment markers stripped: enough
// for BM25 to match "parses the config" without indexing whole essays.
std::string doc_head_of(std::string_view doc, std::string_view language) {
    constexpr std::size_t kMax = 160;
    std::string out;
    bool space = false;
    for (const char c : extract::doc_text(core::utf8::head(doc, kMax * 2), language)) {
        if (out.size() >= kMax && (static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            break;
        }
        if (c == '/' || c == '*' || c == '#' || c == '"' || c == '\'' || c == '-' || c == '!') {
            space = true;
            continue;
        }
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            space = true;
            continue;
        }
        if (space && !out.empty()) {
            out += ' ';
        }
        space = false;
        out += c;
    }
    return out;
}

std::string_view slice(std::string_view text, extract::Span s) {
    return s.empty() || s.end > text.size() ? std::string_view{}
                                            : text.substr(s.begin, s.end - s.begin);
}

} // namespace

std::vector<std::string> doc_heads_of(const extract::FileFacts& facts, std::string_view text) {
    std::vector<std::string> out;
    out.reserve(facts.defs.size());
    for (const auto doc : facts.defs.doc) {
        out.push_back(doc_head_of(slice(text, doc), facts.language));
    }
    if (std::ranges::all_of(out, &std::string::empty)) {
        out.clear();
    }
    return out;
}

} // namespace ulsp::analysis::index
