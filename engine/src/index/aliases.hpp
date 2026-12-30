// The names imports give a symbol: `start()` after `import { open as start } from './till'` is
// `open`, through a file that hands it on too.
#ifndef ULSP_ENGINE_SRC_INDEX_ALIASES_HPP
#define ULSP_ENGINE_SRC_INDEX_ALIASES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

/// What is read of a file serves every symbol that is asked about.
class Aliases {
public:
    /// Of names, as the facts of the snapshot spell them.
    using Names = std::set<std::string_view>;

    /// `snap` must outlive it.
    explicit Aliases(const IndexSnapshot& snap) : snap_(snap) {}

    /// Whether reference `ref` of `file` is `target` by another name.
    bool at(analysis::index::Row target, std::uint32_t file,
            const analysis::extract::FileFacts& facts, std::uint32_t ref);

    /// What reference `ref` of `file` may be called where it is declared, by the imports it is
    /// taken through, its own name too. That it reaches a symbol from there an edge says; this
    /// says by which name.
    const Names& of(std::uint32_t file, const analysis::extract::FileFacts& facts,
                    std::uint32_t ref);

    /// Lets go of all that was read, and of what of() gave.
    void forget() {
        imports_.clear();
        names_.clear();
    }

private:
    /// What the imports of a file bind.
    struct Imports {
        /// By the name in the file, what it is called where it is taken from.
        std::unordered_map<std::string_view, std::vector<std::string_view>> bound;
        bool passes = false;             // `export * from './till'`
        std::vector<std::uint32_t> from; // the files
    };

    const Imports& imports_of(std::uint32_t file);
    const Names& names(std::uint32_t file, std::string_view name, int hops);

    const IndexSnapshot& snap_;
    std::unordered_map<std::uint32_t, Imports> imports_;
    std::map<std::tuple<std::uint32_t, int, std::string_view>, Names> names_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ALIASES_HPP
