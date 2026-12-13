// What the preprocessor leaves open: which `#if` branch is read is not known,
// but a place in one branch is never read together with a place in another
// branch of the same `#if`, and always with what its own branches hold.
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::Span;

bool holds(Span span, std::uint32_t at) {
    return span.begin <= at && at < span.end;
}

/// Whether some branch holds `place` and not `reader`.
bool doubtful(std::span<const Span> branches, std::uint32_t place, std::uint32_t reader) {
    return std::ranges::any_of(branches,
                               [&](Span b) { return holds(b, place) && !holds(b, reader); });
}

/// Whether `place` and `reader` are in two branches of one `#if`. Those touch:
/// `#else` ends the branch before it, and `#endif` is in none.
bool exclusive(std::span<const Span> branches, std::uint32_t place, std::uint32_t reader) {
    for (const auto branch : branches) {
        if (!holds(branch, place) || holds(branch, reader)) {
            continue;
        }
        auto chain = branch;
        for (auto grown = true; grown;) {
            grown = false;
            for (const auto next : branches) {
                if (next.begin == chain.end || next.end == chain.begin) {
                    chain = {std::min(chain.begin, next.begin), std::max(chain.end, next.end)};
                    grown = true;
                }
            }
        }
        if (holds(chain, reader)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool CppLookup::in_conditional(FileId file, std::uint32_t offset, const From& at) const {
    const auto& branches = rec(file).surface().cpp->conditionals;
    if (doubtful(branches, offset, file == at.file ? at.offset : extract::kNone)) {
        return true;
    }
    const auto includes = unit_->tu.conditional(file);
    const auto& around = rec(root_).surface().cpp->conditionals;
    return !includes.empty() &&
           std::ranges::all_of(includes, [&](const TranslationUnit::Conditional& include) {
               return include.nested || at.file != root_ ||
                      doubtful(around, include.root_line, at.offset);
           });
}

bool CppLookup::excluded(FileId file, std::uint32_t offset, const From& at) const {
    if (file == at.file && exclusive(rec(file).surface().cpp->conditionals, offset, at.offset)) {
        return true;
    }
    const auto includes = unit_->tu.conditional(file);
    const auto& around = rec(root_).surface().cpp->conditionals;
    return at.file == root_ && !includes.empty() &&
           std::ranges::all_of(includes, [&](const TranslationUnit::Conditional& include) {
               return include.root_line != extract::kNone &&
                      exclusive(around, include.root_line, at.offset);
           });
}

bool CppLookup::shown(FileId file, std::uint32_t offset, const From& at) const {
    return unit_->tu.before(file, offset, at.point) && !excluded(file, offset, at);
}

bool CppLookup::excluded(SymRef def, std::uint32_t at) const {
    return excluded(def.file, rec(def.file).surface().defs.range[def.def].bytes.begin,
                    from({.offset = at}));
}

bool CppLookup::macro_before(Sid name, TuPoint limit) const {
    return std::ranges::any_of(ws_.cpp_names.by_name(name), [&](const CppName& e) {
        return e.kind == CppName::Kind::macro &&
               unit_->tu.before(e.file, rec(e.file).surface().cpp->macro_at[e.row], limit);
    });
}

} // namespace ulsp::analysis::resolve
