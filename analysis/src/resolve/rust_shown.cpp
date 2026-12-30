#include "rust_shown.hpp"

#include "rust_uses.hpp"

#include <algorithm>
#include <functional>
#include <ranges>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;

std::string_view module_around(const extract::FileFacts& facts, std::uint32_t at) {
    const auto def = extract::definition_at(facts, at);
    return def == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[def]);
}

/// `#[macro_use] mod rules;`
bool shows_macros(const extract::FileFacts& facts, std::uint32_t def) {
    return facts.defs.kind[def] == DefKind::module &&
           (facts.defs.modifiers[def] & extract::modifier::exported) != 0;
}

std::size_t before(const std::vector<std::uint32_t>& places, std::uint32_t at) {
    return static_cast<std::size_t>(std::ranges::lower_bound(places, at) - places.begin());
}

} // namespace

RustMacrosAbove::RustMacrosAbove(const extract::FileFacts& facts) {
    const auto& defs = facts.defs; // in the order of the text
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] == DefKind::macro) {
            named_[facts.str(defs.name[d])].push_back(defs.range[d].bytes.begin);
        } else if (shows_macros(facts, d)) {
            modules_.push_back(defs.range[d].bytes.begin);
        }
    }
}

std::size_t RustMacrosAbove::count(std::string_view name, std::uint32_t at) const {
    const auto own = named_.find(name);
    return before(modules_, at) + (own == named_.end() ? 0 : before(own->second, at));
}

RustGivenTo::RustGivenTo(const extract::FileFacts& facts, const RustMacrosAbove& above)
    : given_(*facts.given) {
    calls_.reserve(given_.size());
    constexpr std::uint64_t prime = 1099511628211ULL;
    for (std::uint32_t call = 0; call < given_.size(); ++call) {
        const auto macro = facts.str(given_.macro[call]);
        const auto outer = given_.outer[call]; // which begins above it
        calls_.push_back(
            ((outer == kNone ? 0U : calls_[outer]) * prime + std::hash<std::string_view>{}(macro)) *
                prime +
            above.count(macro, given_.text[call].begin) + 1U);
    }
}

std::uint64_t RustGivenTo::at(std::uint32_t at) const {
    const auto call = given_.around(at);
    return call == kNone ? 0U : calls_[call];
}

std::vector<std::string> rust_shown(StringPool& strings, const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& defs = facts.defs;
    const RustMacrosAbove above(facts);
    const RustGivenTo given(facts, above);
    // A module inside this one sees what a private `use` shows too.
    for (const auto& use : RustUses(strings, facts).all) {
        if (use.in_block) {
            continue;
        }
        const auto at = facts.imports.range[use.row].bytes.begin;
        std::string line(use.reexport ? "pub" : use.restriction);
        line += use.given         ? "given " + std::to_string(given.at(at))
                : use.conditional ? "#[cfg]"
                                  : "";
        line += use.of_crate ? "extern" : "";
        for (const auto& part : use.path) {
            line += part + "::";
        }
        line += '\x1f' + use.bound + '\x1f' + use.space;
        if (use.path.size() == 1) { // `pub(crate) use m;` of the `macro_rules! m` above it
            line += '\x1f' + std::to_string(above.count(use.path.front(), at));
        }
        out.push_back(std::move(line));
    }
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if ((defs.modifiers[d] & extract::modifier::relocated) != 0) {
            out.push_back("path " + std::string(facts.str(defs.qualified_name[d])) + '\x1f' +
                          std::string(facts.receiver_of(d)));
        }
    }
    // A macro called among the items may write any of them (RustPaths::Query::writes_items).
    for (std::size_t i = 0; i < facts.macro_blocks.size(); ++i) {
        if (const auto at = facts.macro_blocks[i]; at.empty()) {
            out.push_back("items " + std::string(facts.str(facts.macro_names[i])) + '\x1f' +
                          std::string(module_around(facts, at.begin)));
        }
    }
    const auto first = static_cast<std::ptrdiff_t>(out.size());
    for (std::uint32_t call = 0; call < facts.given->size(); ++call) {
        out.push_back("given " + std::to_string(given.call(call)) + '\x1f' +
                      std::string(module_around(facts, facts.given->text[call].begin - 1)));
    }
    std::ranges::sort(out.begin() + first, out.end());
    const auto rows = std::views::iota(0U, static_cast<std::uint32_t>(defs.size()));
    if (std::ranges::none_of(rows, [&](std::uint32_t d) {
            return defs.kind[d] == DefKind::macro || shows_macros(facts, d);
        })) {
        return out;
    }
    // A macro is seen below it: which of the file's modules that is.
    for (const auto d : rows) {
        if (defs.kind[d] != DefKind::macro && defs.kind[d] != DefKind::module) {
            continue;
        }
        // `#[macro_use]` and `#[cfg]` on it say what is in scope below, or that it is in a block.
        namespace m = extract::modifier;
        const auto how = defs.modifiers[d] & (m::exported | m::conditional | m::given);
        out.push_back("macro " + std::to_string(how) + (facts.block_of(d).empty() ? " " : " in ") +
                      std::string(facts.str(defs.name[d])) + '\x1f' +
                      std::to_string(given.at(defs.range[d].bytes.begin)));
    }
    return out;
}

} // namespace ulsp::analysis::resolve
