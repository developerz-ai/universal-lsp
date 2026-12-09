#include "store.hpp"

namespace app::internal {

int rank(const Store& store) {
    return store.size();
}

} // namespace app::internal
