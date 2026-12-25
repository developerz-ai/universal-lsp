// The words of the doubts in `ulsp affected --json`. Kept apart from the walk so that adding a
// doubt kind does not push the walk over the file-size limit.
#include "engine/index/affected.hpp"

#include <string_view>

namespace ulsp::indexer {

std::string_view to_string(DoubtKind kind) noexcept {
    switch (kind) {
    case DoubtKind::entry_point:
        return "entry_point";
    case DoubtKind::test_support:
        return "test_support";
    case DoubtKind::unused_file:
        return "unused_file";
    case DoubtKind::unread_uses:
        return "unread_uses";
    }
    return "";
}

} // namespace ulsp::indexer
