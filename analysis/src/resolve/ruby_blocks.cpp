// A bare call that no class answers: the `def`, the `let` or the `subject` of the example group
// it is written in, a method at the top of its file, one of a rake namespace.
#include "analysis/extract/block_scopes.hpp"
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::kNone;

Outcome RubyLookup::of_a_block(Sid name, std::uint32_t enclosing) {
    const auto rows = self_.by_name.find(name);
    const auto& facts = lookup_.facts_;
    std::vector<std::uint32_t> free;
    std::ranges::copy_if(rows, std::back_inserter(free),
                         [&](std::uint32_t d) { return extract::free_method(facts, d); });
    if (free.empty() || lookup_.at_ == kNone || facts.quoted_at(lookup_.at_) != kNone) {
        return {};
    }
    if (!blocks_) {
        blocks_ = std::make_unique<extract::BlockScopes>(facts);
    }
    const auto place = [&](std::uint32_t d) {
        return blocks_->at(facts.defs.name_range[d].bytes.begin);
    };
    const auto here = blocks_->at(lookup_.at_);
    // The methods of a class that a group holds run on another object than its examples.
    const bool in_class = lookup_.owner_of(enclosing).has_value();
    std::vector<SymRef> found;
    std::uint32_t best = 0;
    for (const auto d : free) {
        ws_.candidates_examined.step();
        const auto scope = place(d);
        if (scope != kNone && (in_class || !blocks_->within(here, scope))) {
            continue;
        }
        const auto depth = blocks_->depth(scope);
        if (depth > best) {
            found.clear();
            best = depth;
        }
        if (depth == best) {
            found.push_back({lookup_.file_, d});
        }
    }
    if (found.empty()) {
        return {};
    }
    // `let(:till)` of a context is the one that a helper of the group around it runs with. What
    // an example itself calls is no nested group's.
    const auto& tests = facts.tests;
    const auto after = std::ranges::upper_bound(tests.range, lookup_.at_, {},
                                                [](const auto& r) { return r.bytes.begin; });
    const auto marker = after - tests.range.begin();
    const bool in_example =
        marker != 0 && extract::runs(tests.kind[static_cast<std::size_t>(marker - 1)]) &&
        lookup_.at_ < tests.range[static_cast<std::size_t>(marker - 1)].bytes.end;
    for (const auto d : free) {
        const auto scope = place(d);
        if (!in_example && here != kNone && scope != here && blocks_->within(scope, here)) {
            found.push_back({lookup_.file_, d});
        }
    }
    auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
    if (in_class) {
        o.demote(); // an ancestor that is not here may have one of its own
    }
    return o;
}

bool RubyLookup::on_another(std::string_view given) {
    while (!given.empty()) {
        const auto method = given.substr(0, given.find(' '));
        given.remove_prefix(std::min(given.size(), method.size() + 1));
        if (method == extract::kOwnBlock) {
            continue;
        }
        if (extract::ruby_evaluates(method)) {
            return true;
        }
        const auto sid = lookup_.consult(method);
        const auto [known, fresh] = ws_.ruby_rebinding.try_emplace({self_.family, sid}, false);
        if (fresh) { // `each` and `run` have hundreds of definitions, and blocks everywhere
            known->second = std::ranges::any_of(ws_.names.by_name(sid), [&](const NameEntry& e) {
                ws_.candidates_examined.step();
                return e.family == self_.family &&
                       (rec(e.ref.file).surface().defs.modifiers[e.ref.def] &
                        extract::modifier::rebinds) != 0;
            });
        }
        if (known->second) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve
