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

/// The innermost branch of `file` around `at`, or kNone.
std::uint32_t innermost(const FileRecord& file, std::uint32_t at) {
    const auto& branches = file.surface().cpp->conditionals;
    const auto after = std::ranges::upper_bound(branches, at, {}, &Span::begin);
    auto row = after == branches.begin() ? extract::kNone
                                         : static_cast<std::uint32_t>(after - branches.begin()) - 1;
    while (row != extract::kNone && !holds(branches[row], at)) {
        row = file.cpp_owners->around[row];
    }
    return row;
}

/// Whether a branch holds `place`, in `there`, whose condition holds in none of
/// the branches around `reader`, in `here`, and is none of `given`. One condition
/// spelled twice is the same: a macro that changes in between is not looked for.
bool doubtful(const FileRecord& there, std::uint32_t place, const FileRecord& here,
              std::uint32_t reader, std::span<const std::uint32_t> given = {}) {
    const auto& cpp = *there.surface().cpp;
    const auto& conditions = here.surface().cpp->condition;
    const auto around = innermost(here, reader);
    for (auto b = innermost(there, place); b != extract::kNone; b = there.cpp_owners->around[b]) {
        if ((&there == &here && holds(cpp.conditionals[b], reader)) ||
            std::ranges::find(given, cpp.condition[b]) != given.end()) {
            continue;
        }
        auto h = around;
        while (h != extract::kNone && conditions[h] != cpp.condition[b]) {
            h = here.cpp_owners->around[h];
        }
        if (h == extract::kNone) {
            return true;
        }
    }
    return false;
}

/// Whether `place` and `reader` are in two branches of one `#if`.
bool exclusive(const FileRecord& file, std::uint32_t place, std::uint32_t reader) {
    const auto& branches = file.surface().cpp->conditionals;
    const auto& around = file.cpp_owners->around;
    const auto& chain = file.cpp_owners->chain;
    auto one = innermost(file, place);
    if (one == extract::kNone || holds(branches[one], reader)) {
        return false;
    }
    while (around[one] != extract::kNone && !holds(branches[around[one]], reader)) {
        one = around[one];
    }
    auto other = innermost(file, reader); // beside `one`, when an `#if` around `place` has it
    while (other != extract::kNone && around[other] != around[one]) {
        other = around[other];
    }
    return other != extract::kNone && chain[other] == chain[one];
}

} // namespace

bool CppLookup::in_conditional(FileId file, std::uint32_t offset, const From& at,
                               std::span<const std::uint32_t> given) const {
    const auto& here = rec(at.file);
    if (doubtful(rec(file), offset, here, at.offset, given)) {
        return true;
    }
    const auto includes = unit_->tu.conditional(file, at.point);
    return !includes.empty() &&
           std::ranges::all_of(includes, [&](const TranslationUnit::Conditional& include) {
               return include.nested || at.file != root_ ||
                      doubtful(here, include.root_line, here, at.offset);
           });
}

bool CppLookup::excluded(FileId file, std::uint32_t offset, const From& at) const {
    if (file == at.file && exclusive(rec(file), offset, at.offset)) {
        return true;
    }
    const auto includes = unit_->tu.conditional(file, at.point);
    return at.file == root_ && !includes.empty() &&
           std::ranges::all_of(includes, [&](const TranslationUnit::Conditional& include) {
               return include.root_line != extract::kNone &&
                      exclusive(rec(root_), include.root_line, at.offset);
           });
}

bool CppLookup::conditional(FileId file, std::uint32_t offset, std::uint32_t at) const {
    return in_conditional(file, offset, from({.offset = at}));
}

bool CppLookup::excluded(FileId file, std::uint32_t offset, std::uint32_t at) const {
    return excluded(file, offset, from({.offset = at}));
}

bool CppLookup::shown(FileId file, std::uint32_t offset, const From& at) const {
    return unit_->tu.before(file, offset, at.point) && !excluded(file, offset, at);
}

bool CppLookup::excluded(SymRef def, std::uint32_t at) const {
    return excluded(def.file, rec(def.file).surface().defs.range[def.def].bytes.begin,
                    from({.offset = at}));
}

} // namespace ulsp::analysis::resolve
