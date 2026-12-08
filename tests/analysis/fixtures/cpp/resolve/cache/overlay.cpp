#include "overlay.hpp"

namespace app::cache {
std::string base_dir(const std::string& root) {
    return root + "/.cache";
}
} // namespace app::cache
