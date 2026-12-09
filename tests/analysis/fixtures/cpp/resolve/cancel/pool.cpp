#include <stop_token>

namespace app::cancel {
namespace {
// Internal linkage: no other file can call this, whatever it spells.
bool stop_requested(const int* state) {
    return state == nullptr;
}
} // namespace

bool poll(const int* state) {
    return stop_requested(state);
}
} // namespace app::cancel
