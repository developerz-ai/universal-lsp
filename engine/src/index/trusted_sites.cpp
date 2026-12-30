#include "index/trusted_sites.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/hash.hpp"
#include "index/name_subject.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {

bool on_trust(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t ref) {
    return std::ranges::binary_search(snap.files()[file]->resolved.trusted_refs, ref);
}

bool trusted_at(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
                std::string_view name, std::uint32_t begin) {
    const auto& record = *snap.files()[file];
    const auto& trusted = record.resolved.trusted_refs;
    if (trusted.empty()) {
        return false; // most files: nothing is hashed for them
    }
    const auto& facts = record.extracted->facts();
    const bool moved = core::hash128(text) != record.content;
    return std::ranges::any_of(trusted, [&](std::uint32_t r) {
        return r < facts.refs.size() && facts.written(r) == name &&
               (moved || facts.refs.range[r].bytes.begin == begin);
    });
}

std::vector<ReferenceSite> trusted_sites(const IndexSnapshot& snap, std::uint32_t node) {
    std::vector<ReferenceSite> out;
    const NodeRef& subject = snap.graph().ref(node);
    if (subject.row == kNoIndex || type_of_member(snap, subject.row) == kNoIndex) {
        return out;
    }
    const auto name = snap.symbols().name(subject.row);
    const auto language = snap.files()[subject.file]->language();
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.resolved.trusted_refs.empty() || record.language() != language ||
            !analysis::extract::may_have(record.extracted->beside().words, name)) {
            continue;
        }
        const auto& facts = record.extracted->facts();
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.written(r) == name && on_trust(snap, file, r)) {
                const auto& range = facts.refs.range[r];
                out.push_back({.file = file,
                               .begin = range.bytes.begin,
                               .end = range.bytes.end,
                               .certain = false,
                               .source = snap.file_node(file),
                               .line = range.start_line});
            }
        }
    }
    std::ranges::sort(out, {}, [](const ReferenceSite& s) { return std::pair(s.file, s.begin); });
    return out;
}

} // namespace ulsp::indexer
