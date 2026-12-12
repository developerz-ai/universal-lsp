#include "store.hpp"

namespace {
using namespace graph_lite::internal;

int rank(const Store& store) {
    return store.size();
}
} // namespace
