// The definitions elsewhere that share a symbol's qualified name, for a walk that would rather
// follow one too many than stop at one too few (engine/index/affected.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP
#define ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/name_subject.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace ulsp::indexer {

/// For one walk: what has a simple name is looked for once, however many of the hundred functions
/// called `run` it comes by.
class SameNames {
public:
    /// `snap` must outlive it.
    explicit SameNames(const IndexSnapshot& snap) : snap_(snap) {}

    /// The nodes with the qualified name of `row`, its own among them: a type or a module
    /// wherever it is opened again.
    std::vector<std::uint32_t> of(analysis::index::Row row);

    /// The C or C++ functions that may be `node`, declared or defined elsewhere: where the syntax
    /// does not say what one of the two takes (`int size();` in a header, an `#if` among the
    /// parameters), no edge joins them (ADR 0020).
    std::vector<std::uint32_t> maybe_twins(std::uint32_t node);

private:
    std::span<const analysis::index::Row> alike(analysis::index::Row row);
    bool open_parameters(analysis::index::Row function);

    const IndexSnapshot& snap_;
    NamesakeLists lists_;
    analysis::FlatMap<analysis::index::Row, bool> open_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP
