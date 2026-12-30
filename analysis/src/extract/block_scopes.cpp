#include "analysis/extract/block_scopes.hpp"

#include "import_scopes.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract {

BlockScopes::BlockScopes(const FileFacts& facts) {
    if (facts.language != "ruby") {
        return;
    }
    std::vector<std::pair<Span, bool>> blocks;
    for (std::size_t t = 0; t < facts.tests.size(); ++t) {
        if (facts.tests.kind[t] == TestKind::suite) {
            blocks.emplace_back(facts.tests.range[t].bytes, true);
        }
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == DefKind::section) {
            blocks.emplace_back(facts.defs.range[d].bytes, false);
        }
    }
    std::ranges::sort(blocks, {}, [](const auto& block) {
        return std::tuple(block.first.begin, ~block.first.end);
    });
    std::vector<std::uint32_t> open;
    for (const auto& [span, suite] : blocks) {
        while (!open.empty() && spans_[open.back()].end <= span.begin) {
            open.pop_back();
        }
        parents_.push_back(open.empty() ? kNone : open.back());
        open.push_back(static_cast<std::uint32_t>(spans_.size()));
        spans_.push_back(span);
        suites_.push_back(suite);
    }
}

std::uint32_t BlockScopes::at(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(spans_, at, {}, &Span::begin);
    auto scope =
        next == spans_.begin() ? kNone : static_cast<std::uint32_t>(next - spans_.begin() - 1);
    while (scope != kNone && spans_[scope].end <= at) {
        scope = parents_[scope];
    }
    return scope;
}

bool BlockScopes::within(std::uint32_t inner, std::uint32_t outer) const {
    while (inner != outer && inner != kNone) {
        inner = parents_[inner];
    }
    return inner == outer;
}

bool BlockScopes::shared(std::uint32_t scope) const {
    while (scope != kNone && suites_[scope]) {
        scope = parents_[scope];
    }
    return scope != kNone;
}

std::uint32_t BlockScopes::depth(std::uint32_t scope) const {
    std::uint32_t out = 0;
    for (; scope != kNone; scope = parents_[scope]) {
        ++out;
    }
    return out;
}

std::vector<std::uint32_t> confined(const FileFacts& facts) {
    auto out = titled_tests(facts);
    const BlockScopes blocks(facts);
    if (facts.snippets.empty() && blocks.empty() && facts.defs.block.empty()) {
        return out;
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto at = facts.defs.name_range[d].bytes.begin;
        if (facts.quoted_at(at) != kNone || of_a_block(facts, d) ||
            (free_method(facts, d) && blocks.confines(blocks.at(at)))) {
            out.push_back(d);
        }
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

bool of_a_block(const FileFacts& facts, std::uint32_t def) {
    const auto around = facts.defs.parent[def];
    const bool of_a_value = around != kNone && holds_value(facts.defs.kind[around]);
    const auto block = facts.block_of(def);
    return !block.empty() && block.begin < facts.defs.range[def].bytes.begin && !of_a_value &&
           detail::holds_scripts(facts.language) && facts.language != "javascript";
}

Span seen_within(const FileFacts& facts, std::uint32_t def) {
    const auto around = facts.defs.parent[def];
    const auto block = facts.block_of(def);
    const bool of_a_function = around != kNone && callable(facts.defs.kind[around]);
    return block.empty() && of_a_function ? facts.defs.range[around].bytes : block;
}

bool seen_at(const FileFacts& facts, std::uint32_t def, std::uint32_t at) {
    const auto seen = seen_within(facts, def);
    return seen.empty() || (seen.begin <= at && at < seen.end);
}

std::string_view given_to(const FileFacts& facts, std::uint32_t def) {
    const auto object = facts.receiver_of(def);
    if (facts.defs.kind[def] != DefKind::function || object.empty() ||
        !detail::holds_scripts(facts.language)) {
        return {};
    }
    return object.substr(object.front() == kVariableToo ? 1 : 0);
}

std::string_view given_alone(const FileFacts& facts, std::uint32_t def) {
    return facts.receiver_of(def).starts_with(kVariableToo) ? std::string_view{}
                                                            : given_to(facts, def);
}

std::string_view made_of(std::string_view target) {
    constexpr std::string_view word = "new";
    const auto type = target.starts_with(word) ? target.find_first_not_of(" \t\r\n", word.size())
                                               : std::string_view::npos;
    return type == std::string_view::npos || type == word.size() ? std::string_view{}
                                                                 : target.substr(type);
}

bool free_method(const FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    // `def self.f` is of the one object, and `def till.f` of another: that one's qualified name
    // is longer.
    return facts.language == "ruby" && defs.kind[def] == DefKind::method &&
           defs.parent[def] == kNone &&
           (defs.modifiers[def] & (modifier::static_ | modifier::receiver)) == 0 &&
           defs.qualified_name[def].length == defs.name[def].length;
}

} // namespace ulsp::analysis::extract
