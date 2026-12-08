// The pure half of `ulsp hook pre-tool-use` (plan 101 slice 21, fail-open
// hooks): the identifier-shaped words of a Grep regex or a Glob pattern, the
// hint text naming where those words are defined, and the Claude Code
// PreToolUse JSON that carries it. No I/O here; verbs_hook.cpp does the rest.
#ifndef ULSP_ENGINE_CLI_HOOK_HINT_HPP
#define ULSP_ENGINE_CLI_HOOK_HINT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cli {

enum class PatternKind : std::uint8_t { regex, glob };

/// Words longer than this are cut: a lookup key, not a document.
inline constexpr std::size_t max_identifier_length = 128;
/// The hint stays far under Claude Code's 10k inline limit: it rides along
/// with every Grep, so it must cost less than the read it saves.
inline constexpr std::size_t max_hint_chars = 1200;
/// A longer workspace root is left out of the suggested call rather than
/// crowding out the definitions.
inline constexpr std::size_t max_root_in_hint = 400;

/// Identifier-shaped words (`[A-Za-z_][A-Za-z0-9_]{2,}`) of `pattern`, in
/// order, deduplicated, at most `max`. Regex escapes, character classes,
/// group flags and quantifiers are not words; neither are a few keywords
/// (`def`, `function`, ...) that name no symbol. For a glob only the last
/// path segment counts and a word after `.` (an extension) is dropped.
std::vector<std::string> pattern_identifiers(std::string_view pattern, PatternKind kind,
                                             std::size_t max = 3);

struct HintSymbol {
    std::string kind;
    std::string name;
    std::string location; // path:line
    std::string handle;   // #xxxxxx
};

/// One looked-up word: the definitions shown and how many there are in all.
struct HintMatch {
    std::string word;
    std::vector<HintSymbol> symbols;
    std::size_t total = 0;
};

/// Factual lines naming the definitions and the one `explore` call that
/// returns them; "" when nothing matched. At most `max_hint_chars`. Control
/// bytes in index-derived fields (a file name may hold a newline) print as
/// `?`. A non-empty `root` (the agent works below the indexed workspace) is
/// passed to the suggested shell call as `--root`; a root that cannot be shown
/// safely or within `max_root_in_hint` drops the shell call, keeping the MCP one.
std::string hint_text(const std::vector<HintMatch>& matches, std::string_view root = {});

/// `{"hookSpecificOutput":{"hookEventName":"PreToolUse","additionalContext":…}}`:
/// context only, no permission decision, so the tool call always proceeds.
std::string hook_output(std::string_view context);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_HOOK_HINT_HPP
