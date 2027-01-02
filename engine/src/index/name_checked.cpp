#include "index/name_checked.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"

#include <algorithm>
#include <cstddef>
#include <set>

namespace ulsp::indexer {

using analysis::extract::name_byte;
using analysis::extract::Span;

Span function_around(const analysis::extract::FileFacts& facts, std::uint32_t begin,
                     std::uint32_t size) {
    const auto& defs = facts.defs;
    Span out{0, size};
    bool found = false;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const Span& each = defs.range[d].bytes;
        const bool around = each.begin <= begin && begin < each.end;
        if (around && analysis::extract::callable(defs.kind[d]) &&
            (!found || each.end - each.begin > out.end - out.begin)) {
            out = {each.begin, std::min(each.end, size)};
            found = true;
        }
    }
    return out;
}

bool names_its_type(const IndexSnapshot& snap, std::string_view code,
                    const std::function<bool(std::string_view type)>& related) {
    const auto& t = snap.symbols();
    std::set<std::string_view> read;
    for (std::size_t at = 0; at < code.size();) {
        if (!name_byte(code[at])) {
            ++at;
            continue;
        }
        const auto begin = at;
        while (at < code.size() && name_byte(code[at])) {
            ++at;
        }
        const auto word = code.substr(begin, at - begin);
        if (!read.insert(word).second) {
            continue;
        }
        const bool type = std::ranges::any_of(snap.exact(word), [&](auto row) {
            return t.name(row) == word && analysis::graph::names_type(t.kind[row]);
        });
        if (type && related(word)) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
