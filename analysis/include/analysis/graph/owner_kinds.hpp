// What C++ out-of-line definitions are defined in. `void client::notify() {}`
// reads the same whether `client` is a class or a namespace, and the file that
// says which may be another one, arriving later: their node kind is settled
// across files, while the definition's own kind, part of its key, stays put.
// The whole workspace decides: a name that is a namespace in one program and a
// class in another leaves a method. Only the node's label depends on that.
#ifndef ULSP_ANALYSIS_GRAPH_OWNER_KINDS_HPP
#define ULSP_ANALYSIS_GRAPH_OWNER_KINDS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::graph {

class OwnerKinds {
public:
    /// Whether files of `language` have definitions this is about.
    static bool has_owners(std::string_view language) noexcept { return language == "cpp"; }

    /// `file` now holds `facts`; null: it is gone.
    void replace(resolve::FileId file, const extract::FileFacts* facts);

    /// `def` is spelled like a method and its owner is a namespace.
    bool free_function(const extract::FileFacts& facts, std::uint32_t def) const;

    /// The same for a definition take_touched() returned.
    bool free_function(resolve::SymRef method) const;

    /// The out-of-line definitions whose owner changed since the last call.
    std::vector<resolve::SymRef> take_touched();

    /// How many owners it keeps count of.
    std::size_t size() const noexcept { return owners_.size(); }

private:
    using Key = std::uint64_t; // of the owner's qualified name

    struct Owner {
        std::uint32_t namespaces = 0;
        std::uint32_t classes = 0;
        std::vector<resolve::SymRef> methods;
    };

    struct FileOwners {
        std::vector<Key> namespaces;
        std::vector<Key> classes;
        /// (definition row, its owner), by row.
        std::vector<std::pair<std::uint32_t, Key>> methods;
    };

    bool is_namespace(Key key) const;

    FlatMap<Key, Owner> owners_;
    FlatMap<resolve::FileId, FileOwners> files_;
    FlatSet<Key> touched_;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_OWNER_KINDS_HPP
