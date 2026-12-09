#include <stop_token>

namespace app::worker {
// Member calls on a std type: never the free function in pool.cpp.
void run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
    }
}

bool cancelled(const void* payload) {
    return static_cast<const std::stop_token*>(payload)->stop_requested();
}

// A bare call: pool.cpp's stop_requested has internal linkage.
bool unseen(const int* state) {
    return stop_requested(state);
}
} // namespace app::worker
