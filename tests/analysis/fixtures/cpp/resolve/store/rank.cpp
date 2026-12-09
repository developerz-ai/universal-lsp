#include "store.hpp"

namespace {

// `Store` is app::internal::Store, by the using-directive: never other::Store.
using namespace app::internal;

int rank(const Store& store) {
    return store.size();
}

} // namespace
