// What a type is built on by another name than that of its base: `typealias Base = Till`,
// `Base = Till`, `const Kind = Mixin(Till)`, `_Base = Base[Row]` under an `if`. An edge leads from
// the type to the alias or the variable, or none does, and from that one to the type. Who asks
// whether two types may be related asks here: it proves nothing, and to miss one is to say that a
// member of the one is none of the other.
#ifndef ULSP_ENGINE_SRC_INDEX_BASE_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_BASE_NAMES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The bases that the types of a file name, by the definition that does, each once: `local.Base`
/// and `external.Base` are two, of one name here.
using WrittenBases = analysis::FlatMap<std::uint32_t, std::vector<std::string_view>>;
WrittenBases written_bases(const analysis::extract::FileFacts& facts);

/// Those of `written` that no edge leads to. `linked`: the name of each type that one does. One
/// `Base` there is one here, for the other is another's.
std::vector<std::string_view> not_linked(std::span<const std::string_view> written,
                                         std::multiset<std::string_view> linked);

/// Thread-safe. It is given the snapshot that asks and keeps none, as IndexLayout does: whichever
/// asks has the same files.
class BaseNames {
public:
    /// One step above `node`, dense: the bases of a type, by an edge or by their names in its file,
    /// and what an alias or a variable that is one stands for.
    std::vector<std::uint32_t> of(const IndexSnapshot& snap, std::uint32_t node);

    /// Whether type `node` names a base that no edge leads to: one from outside, or a computed one.
    bool open_ended(const IndexSnapshot& snap, std::uint32_t node);

    /// Whether type `node` names `base` as one of its own, `typing.Protocol` as `Protocol`.
    bool names(const IndexSnapshot& snap, std::uint32_t node, std::string_view base);

private:
    using Nodes = std::vector<std::uint32_t>;

    /// What one file writes. The views are into what its record keeps.
    struct File {
        WrittenBases bases;
        /// Python's `_Base = Till`, which is no definition behind an `if`: what stands in the
        /// statement. By name, read when it is asked for.
        std::map<std::string_view, Nodes> assigned;
    };

    File& file(const IndexSnapshot& snap, std::uint32_t index);
    /// The names of bases that no edge of `node` leads to.
    std::vector<std::string_view> unlinked(const IndexSnapshot& snap, std::uint32_t node);
    void add_named(const IndexSnapshot& snap, std::uint32_t file, std::string_view name,
                   Nodes& out);

    std::mutex mutex_;
    std::map<std::uint32_t, File> files_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_BASE_NAMES_HPP
