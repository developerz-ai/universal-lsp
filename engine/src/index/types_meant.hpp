// Whether a type that a file writes is the one that has a member, or one of its kin: by what the
// index proves of each place that writes the name. Two packages have a `State`, and by its name
// alone (related_types(), name_subject.hpp) the one that a file imports is the other one too.
#ifndef ULSP_ENGINE_SRC_INDEX_TYPES_MEANT_HPP
#define ULSP_ENGINE_SRC_INDEX_TYPES_MEANT_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Whether they are one type, or one is built on the other; true where nobody can say that it is
/// not.
bool related_rows(const IndexSnapshot& snap, analysis::index::Row a, analysis::index::Row b);

/// Of one thread. Borrows the snapshot and the facts.
class TypesMeant {
public:
    using Row = analysis::index::Row;

    /// `facts`: what was indexed of `file`.
    TypesMeant(const IndexSnapshot& snap, std::uint32_t file,
               const analysis::extract::FileFacts& facts)
        : snap_(snap), file_(file), facts_(facts) {}

    /// related_rows() of type `own` and what the file calls `name`. Nothing where it is not proven
    /// of each place that writes the name which type that is.
    std::optional<bool> related(std::string_view name, Row own);

private:
    std::vector<Row> meant(std::string_view name) const; // none: it is not told

    const IndexSnapshot& snap_;
    std::uint32_t file_;
    const analysis::extract::FileFacts& facts_;
    std::map<std::string, std::vector<Row>, std::less<>> meant_;
    std::map<std::pair<std::string, Row>, std::optional<bool>> related_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TYPES_MEANT_HPP
