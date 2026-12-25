// `Publish.call` and `Publish#call`: in the notation of some languages' people a method of the
// class itself and one of its instances, two methods that may have one name (plugin.lua
// `receivers.instance_separator`). In any other language the separators mean the same.
#ifndef ULSP_ENGINE_SRC_INDEX_METHOD_SIDE_HPP
#define ULSP_ENGINE_SRC_INDEX_METHOD_SIDE_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

enum class MethodSide : std::uint8_t {
    unsaid,
    type, // of the class or module itself
    instance,
};

/// What the separator before the last name of `spec` says, its arguments left out: `#`, or
/// `.` and `::`.
MethodSide side_written(std::string_view spec);

/// Leaves out of `rows` the methods `spec` says it does not mean, where it means one there is.
void keep_side(const IndexSnapshot& snap, std::string_view spec,
               std::vector<analysis::index::Row>& rows);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_METHOD_SIDE_HPP
