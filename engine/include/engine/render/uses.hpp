// What a zero is worth, said one way by every answer that reports one. "0
// callers" is a claim about the index; beside it stands what the code says
// (index/name_uses.hpp): the uses of the name no edge explains, the imports that
// give it another name, or that there are none. MCP answers carry it as the line `unexplained: …`,
// and inside a one-line answer (`explore`'s blast radius) as the same words; the CLI's JSON as
// `unexplained_uses`.
//
//   unexplained: 3 uses of the name: app/a.py:3, app/b.py:9, app/c.py:4
//   unexplained: 2 imports under another name: src/app.js:1, src/boot.js:1
//   unexplained: none found in the indexed files
//   unexplained: none, but 1 string spells the name: app/conf.py:1
//   unexplained: unknown, the deadline stopped the search for the name: 312 files were not read
//   unexplained: at least 1 use of the name: app/a.py:3; the deadline stopped the search for the
//     name: 312 files were not read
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
// A "none" also names the source git tracks that is not indexed (render/left_out.hpp):
//
//   unexplained: none found in the indexed files; 1 source file git tracks is not indexed: vendor/
#ifndef ULSP_ENGINE_RENDER_USES_HPP
#define ULSP_ENGINE_RENDER_USES_HPP

#include "engine/index/name_uses.hpp"
#include "engine/render/answers.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

/// How many places a one-line answer names.
inline constexpr std::size_t uses_shown = 5;

/// The words after `unexplained: `, at most `shown` places named.
std::string unexplained(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown = uses_shown);

/// Of a search that is not `complete`: "the deadline stopped the search for the name: 312 files
/// were not read", or that they were left for `relations` (indexer::NameUses::left).
std::string cut_short(const indexer::NameUses& uses);

/// `- path:line  code` per use, at most `shown`, then `- +K more`.
std::string use_lines(const indexer::IndexSnapshot& snap, const std::vector<indexer::NameUse>& uses,
                      std::size_t shown);

/// How many guesses an answer about `symbols` zeroes lists under each: twenty in all, and
/// one at the least.
std::size_t guesses_shown(std::size_t symbols) noexcept;

/// What may use a symbol that nothing certain does (indexer::Unproven::guesses), `shown` of
/// them, each line after `indent` and marked with what it is short of proven by. Empty for
/// none, and when none is shown.
///
///   uncertain (2, none proven):
///   - calls_candidate function guess (pkg/a.py:12) #1f0c2a (candidate 1 of 2)
///   - +1 more
std::string guesses(const indexer::IndexSnapshot& snap, const std::vector<indexer::QueryEdge>& may,
                    std::string_view indent, std::size_t shown);

/// The CLI's part: a line `unexplained: …` per symbol under `answer`, named when
/// there are several, with its guesses, and `data.unexplained_uses`: [{symbol, uses: [{path,
/// line, code}], aliases: […], strings: […], more, complete, unread_files, guesses: [an edge
/// as in `relations`], total_guesses}].
void add_unexplained(Rendered& answer, const indexer::IndexSnapshot& snap,
                     const std::vector<indexer::Unproven>& zeroes, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_USES_HPP
