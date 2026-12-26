// What a zero is worth, said one way by every answer that reports one. "0
// callers" is a claim about the index; beside it stands what the code says
// (index/name_uses.hpp): the uses of the name no edge explains, the imports that
// give it another name, or that there are none. "3 callers" says as little of a fourth: the
// same line is there when the code has more than the edges say, and not when it has none. MCP
// answers carry it as the line `unexplained: …`, and inside a one-line answer (`explore`'s blast
// radius) as the same words; the CLI's JSON as `unexplained_uses`.
//
//   unexplained: 3 uses of the name: app/a.py:3, app/b.py:9, app/c.py:4
//   unexplained: 2 imports under another name: src/app.js:1, src/boot.js:1
//   unexplained: none found in the indexed files
//   unexplained: none, but 1 import or export of it: src/index.ts:1
//   unexplained: none found in the indexed files of erb, html and ruby
//   unexplained: none, but 1 string spells the name: app/conf.py:1
//   unexplained: unknown, the deadline stopped the search for the name: 312 files were not read
//   unexplained: at least 1 use of the name: app/a.py:3; the deadline stopped the search for the
//     name: 312 files were not read
//
// A method that overrides another may run where that one is called, so its zero is no "none":
//
//   unexplained: 4 users of Port.step (src/port.ts:3), which it overrides, may call it
//   unexplained: it overrides a method that is not indexed, and may be called through that
//
// The line is about what the answer does not list as a guess: beside guesses it says
//
//   unexplained: no other use found in the indexed files
//
// An answer about more than the zero (`explore`) parses a few files for it and leaves the rest:
//
//   unexplained: unknown, 12 files that may use the name were not read: `relations` reads all
//   unexplained: at least 1 use of the name: app/a.py:3; 12 files that may use the name were not
//     read: `relations` reads all
//
// A zero with uncertain edges is never their number alone: they are listed under it (`guesses`),
// in every answer but `explore`, whose blast radius counts and names them among the callers.
//
// It is not about the source git tracks that is not indexed: each front end says so once an
// answer (render/left_out.hpp), beside how fresh the index is.
#ifndef ULSP_ENGINE_RENDER_USES_HPP
#define ULSP_ENGINE_RENDER_USES_HPP

#include "engine/index/name_uses.hpp"
#include "engine/render/answers.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

/// How many places a one-line answer names.
inline constexpr std::size_t uses_shown = 5;

/// The words after `unexplained: `, at most `shown` places named.
std::string unexplained(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown = uses_shown);

/// `  overrides Port.step (src/port.ts:3): a call of that may run this one`, a line; "" for a
/// method that overrides none.
std::string overrides(const indexer::IndexSnapshot& snap, std::uint32_t node);

/// `4 users of Port.step (src/port.ts:3), which it overrides, may call it`: why the guesses an
/// answer tells of are some (indexer::NameUses::through_guessed); "" when that is not why.
std::string guessed_through(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses);

/// The line of an answer that looked for the uses of `names` changed names, `other` than those it
/// tells of, in tests alone (indexer::test_evidence); empty for none. `impact` answers in the time
/// of a few reads of the index, and to look everywhere takes a stat of every file.
std::string not_looked_for(std::size_t names, bool other);

/// Of a search that is not `complete`: "the deadline stopped the search for the name: 312 files
/// were not read", or that they were left for `relations` (indexer::NameUses::left).
std::string cut_short(const indexer::NameUses& uses);

/// `+2 uncertain other uses`: guessed ones that are no calls, for an answer about callers. No
/// edge of theirs is a caller, and none is unexplained, so nothing else there tells of them.
std::string uncertain_others(std::size_t count);

/// `- path:line  code` per use, at most `shown`, then `- +K more`.
std::string use_lines(const indexer::IndexSnapshot& snap, const std::vector<indexer::NameUse>& uses,
                      std::size_t shown);

/// How many guesses an answer about `open` lists for each symbol that has some: twenty in
/// all, and one at the least.
std::size_t guesses_shown(const std::vector<indexer::Unproven>& open) noexcept;

/// How a list of what is open about one symbol is written: `of` after its first words, to say
/// whose it is, every line after `indent`, and at most so many guesses and places. Guesses that
/// are not listed are counted: "none found" beside them would be a false zero.
struct OpenStyle {
    std::string_view of{};
    std::string_view indent{};
    std::size_t guesses = 0;
    std::size_t places = uses_shown;
};

/// What the proven uses of a symbol leave open, in the one order of every answer: what may use
/// it (indexer::Unproven::guesses), each marked with what it is short of proven by, then what
/// no edge explains. No place is in both (indexer::drop_guessed).
///
///   uncertain (2, none proven):
///   - calls_candidate function guess (pkg/a.py:12) #1f0c2a (candidate 1 of 2)
///   - +1 more
///   unexplained: 1 use of the name: app/b.py:9
///
/// Of a method that overrides another the first line says why: `uncertain (4, none proven; 4 users
/// of Port.step (src/port.ts:3), which it overrides, may call it):`.
std::string open_lines(const indexer::IndexSnapshot& snap, const indexer::Unproven& open,
                       const OpenStyle& style);

/// The CLI's part: open_lines() per symbol under `answer`, which name it when there are
/// several, and `data.unexplained_uses`: [{symbol, uses: [{path,
/// line, code}], aliases: […], strings: […], through_overridden, more, complete, unread_files,
/// guesses: [an edge as in `relations`], total_guesses}].
void add_unexplained(Rendered& answer, const indexer::IndexSnapshot& snap,
                     const std::vector<indexer::Unproven>& open, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_USES_HPP
