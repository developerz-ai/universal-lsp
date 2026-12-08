#include "cache/overlay.hpp"

namespace app::cli {
int run(const std::string& root) {
    const auto dir = cache::base_dir(root);
    return core::text::width(dir);
}
} // namespace app::cli
