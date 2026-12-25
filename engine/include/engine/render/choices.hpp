// One name, several symbols: which one an answer is about, which it leaves to the asker, and
// a guess that fits many of them on one line.
#ifndef ULSP_ENGINE_RENDER_CHOICES_HPP
#define ULSP_ENGINE_RENDER_CHOICES_HPP

#include "engine/index/queries.hpp"
#include "engine/rpc/json.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

using Symbols = std::vector<std::vector<indexer::Row>>;

/// The first line of an answer that passed over symbols of the same name (indexer::Meant):
/// why, and each of them with its handle. Empty when there are none.
std::string passed_over(const indexer::IndexSnapshot& snap, std::string_view spec,
                        const Symbols& others);

/// What to choose from, a line each: kind, name, place, handle, and how much it is used, which
/// tells the one that matters from a namesake. At most `limit` of them, and how many are left.
std::string candidates(const indexer::IndexSnapshot& snap, const Symbols& symbols,
                       std::size_t limit);

/// The first definition of each symbol, as JSON (render::node_json).
rpc::MutVal symbols_json(rpc::MutDoc& doc, const indexer::IndexSnapshot& snap,
                         const Symbols& symbols);

/// `edges`, all from one side of one symbol, by the guess they are: `error.message` is an edge
/// to every `message` there is, and those are one group. An edge that is no such guess, or is
/// one of three or fewer, is a group of its own. In order; places in `edges`.
std::vector<std::vector<std::size_t>> by_guess(const indexer::IndexSnapshot& snap,
                                               std::span<const indexer::Related> edges);

/// `method message: 17 definitions, a.rb:8 #cd86f9, b.rb:43 #a35a4c, c.rb:52 #240fd3, +14`.
std::string guess_line(const indexer::IndexSnapshot& snap, std::span<const std::uint32_t> nodes);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_CHOICES_HPP
