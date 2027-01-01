// The file that a module of Rust is, `title.rs` or `title/mod.rs` of `mod title;`: the compiler
// finds it by that name, so the one is not renamed without the other.
#ifndef ULSP_ENGINE_SRC_INDEX_MODULE_FILE_HPP
#define ULSP_ENGINE_SRC_INDEX_MODULE_FILE_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace ulsp::indexer {

struct ModuleFile {
    /// Nothing where none is indexed that `mod title;` may be: it may be there all the same,
    /// written by a build or too large.
    std::optional<std::uint32_t> file;
    /// Whether all that has to be renamed with the module is this one file: not where its own
    /// modules lie in a folder that is called after it, whether an index has them or not, nor where
    /// another `mod` declares it too, by its name or by a `#[path]`.
    bool alone = false;
};

/// That of definition `row`; nothing where that is no `mod title;`, or where a `#[path]` says which
/// file it is.
std::optional<ModuleFile> module_file(const IndexSnapshot& snap, analysis::index::Row row);

/// The path of `file` once its module is called `new_name`.
std::string module_path(const std::string& file, std::string_view new_name);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MODULE_FILE_HPP
