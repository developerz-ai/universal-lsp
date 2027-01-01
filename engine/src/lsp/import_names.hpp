// The names that the imports of a file bind, and the parts of a path: what tells a `Till` of its
// own from the one of `shop.Till`.
#ifndef ULSP_ENGINE_SRC_LSP_IMPORT_NAMES_HPP
#define ULSP_ENGINE_SRC_LSP_IMPORT_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "lsp/owners.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// What stands between the names of a path, whatever the language.
inline constexpr std::string_view kSeparators = ".:\\";

/// The last name of `path`, which loses it: `Store` of `shop::Store`.
std::string_view take_last(std::string_view& path);

/// The first name of `path`: `shop` of `shop::Store`.
inline std::string_view first_of(std::string_view path) {
    return path.substr(0, path.find_first_of(kSeparators));
}

/// The directory of `path`, "" at the top.
std::string_view directory_of(std::string_view path);

/// The import that binds a name, and what its module calls it.
struct Bound {
    std::uint32_t import = 0;
    std::string_view original; // empty: the name is the module, but for one `by_default`
    bool by_default = false;   // `import shop from "./shop"`, which says no more of it
};

/// nullopt: none does.
std::optional<Bound> binding(const FileFacts& facts, std::string_view name);

/// The imports of `facts` that bind `name`, one for each way of saying where it is from:
/// `from fast import Till`, and further down `from slow import Till`. A jump tells which of them a
/// place has (imported_python.cpp), and from the name alone nobody can. Rust's `use super::Till` in
/// `mod tests` is the one above again.
std::vector<std::uint32_t> givers(const FileFacts& facts, std::string_view name);

/// Whether the text of the buffer `from` that was indexed takes `name` from where import `bound`
/// of it does: the edges say what that is.
bool stands(const indexer::IndexSnapshot& snap, const Source& from, std::string_view name,
            const Bound& bound);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_IMPORT_NAMES_HPP
