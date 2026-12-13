#include "engine/edit/structural_rewrite.hpp"

#include <algorithm>
#include <limits>

namespace ulsp::edit {
namespace {

bool name_start(char c) {
    return (c >= 'A' && c <= 'Z') || c == '_';
}

bool name_char(char c) {
    return name_start(c) || (c >= '0' && c <= '9');
}

/// A literal run or a `$NAME` of the template.
struct Piece {
    std::string text;
    bool variable = false;
};

std::vector<Piece> parse_template(const indexer::StructuralPattern& pattern,
                                  std::string_view replacement) {
    std::vector<Piece> pieces;
    for (std::size_t i = 0; i < replacement.size();) {
        if (replacement.substr(i, 3) == "$$$") {
            throw indexer::PatternError(
                "the rewrite template `" + std::string(replacement) + "` uses a $$$ run",
                "runs are not captured: bind each node with $X, or rewrite the enclosing "
                "node");
        }
        if (replacement[i] == '$' && i + 1 < replacement.size() && name_start(replacement[i + 1])) {
            std::size_t j = i + 1;
            while (j < replacement.size() && name_char(replacement[j])) {
                ++j;
            }
            std::string name(replacement.substr(i + 1, j - i - 1));
            const auto& bound = pattern.metavariables();
            if (std::find(bound.begin(), bound.end(), name) == bound.end()) {
                throw indexer::PatternError("the rewrite template uses $" + name +
                                                ", which the pattern does not bind",
                                            "use only the pattern's $X names in the template");
            }
            pieces.push_back({std::move(name), true});
            i = j;
            continue;
        }
        if (pieces.empty() || pieces.back().variable) {
            pieces.push_back({"", false});
        }
        pieces.back().text += replacement[i++];
    }
    return pieces;
}

} // namespace

std::vector<TextEdit> structural_rewrite(const indexer::StructuralPattern& pattern,
                                         std::string_view replacement, std::string_view text,
                                         const std::stop_token& stop) {
    const auto pieces = parse_template(pattern, replacement);
    std::vector<TextEdit> edits;
    std::uint32_t covered = 0;
    for (const auto& m : pattern.find(text, std::numeric_limits<std::size_t>::max(), stop)) {
        if (!edits.empty() && m.start_byte < covered) {
            continue; // inside the previous match
        }
        std::string out;
        for (const Piece& p : pieces) {
            if (!p.variable) {
                out += p.text;
                continue;
            }
            const auto b = std::find_if(m.bindings.begin(), m.bindings.end(),
                                        [&](const auto& x) { return x.name == p.text; });
            if (b == m.bindings.end()) { // `$_X`: matched, never captured
                throw indexer::PatternError("$" + p.text + " is not captured",
                                            "name it without a leading underscore");
            }
            out += b->text;
        }
        edits.push_back({m.start_byte, m.end_byte, std::move(out)});
        covered = m.end_byte;
    }
    return edits;
}

} // namespace ulsp::edit
