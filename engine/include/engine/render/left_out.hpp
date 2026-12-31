// What the index leaves out by ulsp's own judgement (workspace/left_out.hpp), in the words
// every front end uses. A zero is only as good as this is visible.
#ifndef ULSP_ENGINE_RENDER_LEFT_OUT_HPP
#define ULSP_ENGINE_RENDER_LEFT_OUT_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/rpc/json.hpp"
#include "engine/workspace/left_out.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::render {

/// How many rows a list shows before "+K more".
inline constexpr std::size_t left_out_listed = 20;

/// What an answer that claims a zero has to add: "23 source files git tracks are not
/// indexed: vendor/, *.pb.go". "" when none is left out, or the disk was not walked yet.
std::string left_out_note(const indexer::IndexStatus& status);

/// The same of what cannot be read: "2 paths could not be read: secrets/, web/key.ts".
std::string unreadable_note(const indexer::IndexStatus& status);

/// A line per row, each with the line that brings it back, and one for an unreadable
/// `.git/index`; "" for an empty report. `indent` starts every line:
///
///   vendor/ (39 tracked files, 23 source): exclude = ["!/vendor/"]
std::string left_out_lines(const workspace::LeftOutReport& report, std::string_view indent,
                           std::size_t listed = left_out_listed);

/// Sets `left_out_source`, `left_out` and `git_index_problem` of `object`
/// (docs/engine/cli-json.md, "index").
void set_left_out(rpc::MutDoc& doc, rpc::MutVal object, const indexer::IndexStatus& status);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_LEFT_OUT_HPP
