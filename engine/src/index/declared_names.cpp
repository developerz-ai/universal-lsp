#include "index/declared_names.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/named_files.hpp"
#include "index/place_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::Span;

namespace {

bool holds(const Span& span, std::uint32_t at) {
    return at >= span.begin && at < span.end;
}

/// Whether `code` closes each bracket that it opens, and no other.
bool is_level(std::string_view code) {
    int depth = 0;
    for (const char c : code) {
        depth += std::string_view("({[").find(c) != std::string_view::npos ? 1 : 0;
        depth -= std::string_view(")}]").find(c) != std::string_view::npos ? 1 : 0;
        if (depth < 0) {
            return false;
        }
    }
    return depth == 0;
}

} // namespace

std::vector<Span> members_of(const FileFacts& facts) {
    using analysis::extract::DefKind;
    const auto& defs = facts.defs;
    std::vector<Span> out;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto around = defs.parent[d];
        if (defs.kind[d] == DefKind::method || defs.kind[d] == DefKind::field ||
            (around != kNone && analysis::extract::names_type(defs.kind[around]))) {
            out.push_back(defs.name_range[d].bytes);
        }
    }
    std::ranges::sort(out, {}, &Span::begin);
    return out;
}

DeclaredNames::DeclaredNames(const FileFacts& facts, std::uint32_t size, std::string_view name,
                             const DefinedIn& subject, bool implicit_self)
    : facts_(facts), size_(size), implicit_self_(implicit_self),
      overloaded_(overloads(facts.language) &&
                  analysis::extract::callable(subject.facts->defs.kind[subject.def])) {
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (facts.str(defs.name[d]) == name &&
            analysis::extract::given_alone(facts, d).empty()) { // else no bare name means it
            defs_.emplace_back(d, side_by_side({&facts, d}, subject));
        }
    }
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto bound = imports.first_bound[i] + k;
            if (facts.str(imports.bound_names[bound]) != name) {
                continue;
            }
            if (imports.reexport[i] == 0) {
                bound_.emplace_back(i, bound);
            } else {
                handed_on_.push_back(imports.range[i].bytes);
            }
        }
    }
}

bool DeclaredNames::is_member(std::uint32_t def) const {
    using analysis::extract::DefKind;
    const auto& defs = facts_.defs;
    const auto around = defs.parent[def];
    return defs.kind[def] == DefKind::method || defs.kind[def] == DefKind::field ||
           (around != kNone && analysis::extract::names_type(defs.kind[around]));
}

Meant DeclaredNames::of_def(std::uint32_t def, SideBySide side) const {
    const auto& defs = facts_.defs;
    const auto around = defs.parent[def];
    auto within = analysis::extract::seen_within(facts_, def);
    if (within.empty()) {
        within = around == kNone ? Span{0, size_} : defs.range[around].bytes;
    }
    return {defs.name_range[def].bytes.begin, within, side == SideBySide::hidden};
}

Meant DeclaredNames::of_import(std::uint32_t import, std::uint32_t bound) const {
    const auto& visible = facts_.imports.bound_visible;
    const bool everywhere = bound >= visible.size() || visible[bound].empty();
    return {facts_.imports.range[import].bytes.begin, everywhere ? Span{0, size_} : visible[bound],
            !overloaded_};
}

std::optional<Meant> DeclaredNames::seen_from(std::uint32_t at) const {
    std::optional<Meant> out;
    const auto take = [&](const Meant& each) {
        const auto size = [](const Meant& of) { return of.within.end - of.within.begin; };
        const bool nearer =
            !out || size(each) < size(*out) || (size(each) == size(*out) && each.one && !out->one);
        if (holds(each.within, at) && nearer) {
            out = each;
        }
    };
    for (const auto& [def, side] : defs_) {
        const bool bare = !is_member(def) || (implicit_self_ && facts_.defs.parent[def] != kNone);
        if (side != SideBySide::apart && bare) {
            take(of_def(def, side));
        }
    }
    for (const auto& [import, bound] : bound_) {
        take(of_import(import, bound));
    }
    return out;
}

std::optional<Meant> DeclaredNames::declared_at(std::uint32_t at) const {
    for (const auto& [def, side] : defs_) {
        if (facts_.defs.name_range[def].bytes.begin == at) {
            return of_def(def, side);
        }
    }
    for (const auto& [import, bound] : bound_) {
        if (holds(facts_.imports.range[import].bytes, at)) {
            return of_import(import, bound);
        }
    }
    return std::nullopt;
}

bool DeclaredNames::apart_at(std::uint32_t at) const {
    return std::ranges::any_of(defs_, [&](const auto& each) {
        return each.second == SideBySide::apart &&
               facts_.defs.name_range[each.first].bytes.begin == at;
    });
}

std::optional<std::uint32_t> DeclaredNames::beside_in_object(std::uint32_t at,
                                                             std::string_view text) const {
    const auto& defs = facts_.defs;
    const auto of_an_object = [&](std::uint32_t def) {
        const auto around = defs.parent[def];
        return is_member(def) &&
               (around == kNone || !analysis::extract::owns_members(defs.kind[around]));
    };
    const auto begins = [](const auto& range) { return range.bytes.begin; };
    const auto found = std::ranges::find(defs.name_range, at, begins);
    const auto own = static_cast<std::uint32_t>(found - defs.name_range.begin());
    if (!is_script(facts_.language) || found == defs.name_range.end() || !of_an_object(own)) {
        return std::nullopt;
    }
    for (const auto& [def, side] : defs_) {
        const auto& one = defs.range[std::min(own, def)].bytes; // in document order
        const auto& two = defs.range[std::max(own, def)].bytes;
        if (side != SideBySide::apart && defs.parent[def] == defs.parent[own] &&
            of_an_object(def) && one.end <= two.begin &&
            is_level(text.substr(one.end, two.begin - one.end))) {
            return defs.name_range[def].bytes.begin;
        }
    }
    return std::nullopt;
}

bool DeclaredNames::handed_on(std::uint32_t at) const {
    return std::ranges::any_of(handed_on_, [&](const Span& each) { return holds(each, at); });
}

std::optional<std::uint32_t> DeclaredNames::handed_on() const {
    return handed_on_.empty() ? std::nullopt : std::optional(handed_on_.front().begin);
}

bool DeclaredNames::gives(std::string_view other, std::uint32_t at) const {
    const auto& imports = facts_.imports;
    return std::ranges::any_of(bound_, [&](const auto& each) {
        const auto [import, bound] = each;
        const auto taken = bound < imports.exported_names.size()
                               ? facts_.str(imports.exported_names[bound])
                               : std::string_view{};
        const auto called = taken.empty() || taken == analysis::extract::kWholeModule
                                ? taken_from(facts_.str(imports.spec[import]),
                                             facts_.str(imports.bound_names[bound]))
                                : taken;
        return holds(imports.range[import].bytes, at) &&
               (called == other || imports.bound_count[import] == 1);
    });
}

} // namespace ulsp::indexer
