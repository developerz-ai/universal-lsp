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

/// The line of an answer about a method that `spec`, as it is written, does not say
/// (indexer::other_side): `"Publish#call" names no method of an instance; this is the class's
/// own, Publish.call`. Empty where it says what `rows` are.
std::string other_side(const indexer::IndexSnapshot& snap, std::string_view spec,
                       const std::vector<indexer::Row>& rows);

/// What to choose from, a line each: kind, name, place, handle, how many places more it has, and
/// how much it is used, which tells the one that matters from a namesake. At most `limit` of them,
/// and how many are left.
std::string candidates(const indexer::IndexSnapshot& snap, const Symbols& symbols,
                       std::size_t limit);

/// `class Shop::Till, opened in 3 places`: what an answer about a container is about, where
/// several files open it (indexer::places_of).
std::string opened_in(const indexer::IndexSnapshot& snap, std::span<const indexer::Row> places);

/// opened_in(), then each place with its handle, a line each; at most `limit`, and how many are
/// left. Empty for no places.
std::string place_lines(const indexer::IndexSnapshot& snap, std::span<const indexer::Row> places,
                        std::size_t limit = 40);

/// Each place, as JSON (render::node_json).
rpc::MutVal places_json(rpc::MutDoc& doc, const indexer::IndexSnapshot& snap,
                        std::span<const indexer::Row> places);

/// A symbol to choose, whose snapshot may be gone.
struct Choice {
    indexer::NodeView view; // of its first definition
    std::string handle;
    std::size_t places = 0; // of a container that several files open
};

std::vector<Choice> choices(const indexer::IndexSnapshot& snap, const Symbols& symbols);

/// Each as JSON (render::node_json), and `place_count` of one that several files open.
rpc::MutVal choices_json(rpc::MutDoc& doc, std::span<const Choice> choices);

/// choices_json() of choices().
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
