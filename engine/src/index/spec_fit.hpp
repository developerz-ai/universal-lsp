// A qualified name as somebody writes it, `Store::get` or `app.Repo.find`, held against the one a
// definition has.
#ifndef ULSP_ENGINE_SRC_INDEX_SPEC_FIT_HPP
#define ULSP_ENGINE_SRC_INDEX_SPEC_FIT_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

using Segments = std::vector<std::string>;

/// `.` for every qualifier: `::`, Ruby's and Java's `#`, PHP's `\`.
std::string dotted(std::string_view spec);

Segments split(std::string_view text, char separator);

/// Worst to best, how a qualified spec names a definition.
enum class Fit : std::uint8_t {
    none,
    directory, // `store.New`: New in a file of the directory store
    module,    // `app.Repo`: Repo in app.py
    suffix,    // `Repo.find`: app.Repo.find
    respelled, // `app.Store`: app::Store
    exact,
};

/// `name`: that of a definition in the file at `path`.
Fit fit(const Segments& spec, const Segments& name, std::string_view path);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SPEC_FIT_HPP
