// The key of an Elixir struct: `%Till{cash: 1}` and `till.cash` are of the module that stands
// there or that a pattern proved, by its whole name, which `alias` says. Of what is proven of no
// module, any struct may be meant.
#include "analysis/graph/vocabulary.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;

namespace {

constexpr std::string_view own_module = "__MODULE__";

std::string_view first_segment(std::string_view module) {
    return module.substr(0, module.find('.'));
}

} // namespace

bool module_written(std::string_view text) {
    return (!text.empty() && text.front() >= 'A' && text.front() <= 'Z') ||
           first_segment(text) == own_module;
}

bool elixir_key(const FileFacts& facts, std::uint32_t ref) {
    const auto context = facts.refs.context[ref];
    return facts.language == "elixir" && facts.refs.receiver[ref].length != 0 &&
           (context == RefContext::read || context == RefContext::write);
}

std::string_view struct_written(const FileFacts& facts, std::uint32_t ref) {
    const auto type = facts.str(facts.refs.receiver_type[ref]);
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    return !type.empty() ? type : module_written(receiver) ? receiver : std::string_view{};
}

std::string FileNames::module_named(std::string_view written, std::uint32_t enclosing) const {
    const auto& defs = facts_->defs;
    const auto first = first_segment(written);
    const auto rest = std::string(written.substr(first.size()));
    if (first == own_module) {
        // In a macro's `quote` it is the module the macro is used in.
        while (enclosing != kNone && defs.kind[enclosing] != DefKind::module) {
            enclosing = defs.kind[enclosing] == DefKind::macro ? kNone : defs.parent[enclosing];
        }
        return enclosing == kNone ? std::string{}
                                  : std::string(facts_->str(defs.qualified_name[enclosing])) + rest;
    }
    // A module inside another is called by its last name there.
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] == DefKind::module && defs.parent[d] != kNone &&
            facts_->str(defs.name[d]) == first) {
            return {};
        }
    }
    const auto& imports = facts_->imports;
    const auto bound = [&](std::string_view name) {
        std::vector<std::string_view> out;
        for (const auto row : binding(name)) {
            out.push_back(facts_->str(imports.spec[row]));
        }
        return out;
    };
    const auto specs = bound(first);
    if (specs.empty()) {
        return std::string(written);
    }
    const auto spec = specs.front();
    const auto outer = first_segment(spec);
    const bool plain = std::ranges::all_of(specs, [&](auto each) { return each == spec; }) &&
                       outer != own_module && (spec == first || bound(outer).empty());
    return plain ? std::string(spec) + rest : std::string{};
}

std::optional<SiteMeaning> FileNames::struct_key(const NameSubject& subject,
                                                 std::uint32_t ref) const {
    const auto& refs = facts_->refs;
    if (subject.language != "elixir" || !subject.member || facts_->language != "elixir") {
        return std::nullopt;
    }
    const auto written = struct_written(*facts_, ref);
    if (!elixir_key(*facts_, ref)) {
        // `cash(t)`, `Till.cash(t)`, `@cash`; but `t.cash()` may be the key's.
        const bool value = refs.receiver[ref].length != 0 && written.empty();
        return value ? SiteMeaning::open : SiteMeaning::other;
    }
    const auto whole = written.empty() ? std::string{} : module_named(written, refs.enclosing[ref]);
    if (whole.empty()) {
        return SiteMeaning::open;
    }
    const auto module = std::string_view(subject.qualified)
                            .substr(0, subject.qualified.size() - subject.name.size() - 1);
    return whole == module ? SiteMeaning::subject : SiteMeaning::other;
}

} // namespace ulsp::indexer
