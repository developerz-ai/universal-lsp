// What a property wrapper of Swift declares beside the property that has it.
#include "analysis/extract/vocabulary.hpp"
#include "index/file_now.hpp"
#include "index/mutation_safety.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;

namespace {

/// The attributes of a property that are the language's own, and make no other member.
bool is_of_the_language(std::string_view attribute) {
    constexpr std::array<std::string_view, 18> those{"available",
                                                     "backDeployed",
                                                     "GKInspectable",
                                                     "IBInspectable",
                                                     "IBOutlet",
                                                     "inlinable",
                                                     "MainActor",
                                                     "nonobjc",
                                                     "NSCopying",
                                                     "NSManaged",
                                                     "objc",
                                                     "ObservationIgnored",
                                                     "preconcurrency",
                                                     "Sendable",
                                                     "usableFromInline",
                                                     "ViewBuilder",
                                                     "_disfavoredOverload",
                                                     "_spi"};
    return std::ranges::find(those, attribute) != those.end();
}

/// Where the parentheses end that `head` has at `open`.
std::size_t behind_parentheses(std::string_view head, std::size_t open) {
    int depth = 0;
    bool quoted = false;
    for (auto at = open; at < head.size(); ++at) {
        const char c = head[at];
        if (c == '\\') {
            ++at;
        } else if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '(') {
            ++depth;
        } else if (!quoted && c == ')' && --depth == 0) {
            return at + 1;
        }
    }
    return head.size();
}

/// Whether an attribute in `head`, what stands before the name of a property, may be a wrapper.
bool has_a_wrapper(std::string_view head) {
    for (auto at = head.find('@'); at != std::string_view::npos; at = head.find('@', at)) {
        const auto begin = ++at;
        while (at < head.size() && (name_byte(head[at]) || head[at] == '.')) {
            ++at;
        }
        if (!is_of_the_language(head.substr(begin, at - begin))) {
            return true;
        }
        at = at < head.size() && head[at] == '(' ? behind_parentheses(head, at) : at;
    }
    return false;
}

/// Whether the type itself has definition `def`, and not each value of it.
bool of_the_type(const analysis::extract::Defs& defs, std::uint32_t def) {
    return (defs.modifiers[def] & analysis::extract::modifier::static_) != 0;
}

} // namespace

bool swift_wrapped(const FileFacts& facts, std::uint32_t def, std::string_view text) {
    const auto begin = facts.defs.range[def].bytes.begin;
    const auto name = facts.defs.name_range[def].bytes.begin;
    return facts.language == "swift" && analysis::extract::holds_value(facts.defs.kind[def]) &&
           has_a_wrapper(text.substr(begin, name - begin));
}

std::optional<MutationBlocker> swift_twin(const FileRecord& rec, FactsNow& now,
                                          std::string_view text, const MutationDefinition& from,
                                          std::string_view owner, std::string_view destination,
                                          bool wrapped) {
    const auto made = "_" + std::string(destination);
    const auto backed = destination.substr(destination.starts_with('_') ? 1 : destination.size());
    const bool may_have_made = wrapped && has_word(text, made);
    if (!may_have_made && (backed.empty() || !has_word(text, backed))) {
        return std::nullopt;
    }
    const auto* read = now.of(text);
    if (read == nullptr) {
        return MutationBlocker{"the names of a property wrapper could not be checked", rec.path, 1};
    }
    const auto& facts = *read;
    const auto& defs = facts.defs;
    const auto own = from.facts.defs.name_range[from.def].bytes;
    const bool of_type = of_the_type(from.facts.defs, from.def);
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.parent[d] == kNone || facts.str(defs.qualified_name[defs.parent[d]]) != owner ||
            of_the_type(defs, d) != of_type || // what a wrapper makes is where its property is
            (rec.path == from.path && defs.name_range[d].bytes == own)) {
            continue; // `isOpen` itself, which is to be `_isOpen`, has that name no longer
        }
        const auto name = facts.str(defs.name[d]);
        if ((wrapped && name == made) ||
            (!backed.empty() && name == backed && swift_wrapped(facts, d, text))) {
            return MutationBlocker{"a property wrapper would declare the name of another member",
                                   rec.path, defs.name_range[d].start_line + 1};
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
