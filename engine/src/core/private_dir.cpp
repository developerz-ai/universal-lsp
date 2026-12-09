#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"

#include <random>
#include <string>
#include <system_error>

namespace ulsp::core {

namespace fs = std::filesystem;

PrivateDir::PrivateDir(const fs::path& parent, std::string_view prefix) {
    std::random_device seed;
    constexpr int attempts = 16;
    for (int i = 0; i < attempts; ++i) {
        fs::path candidate = parent / (std::string(prefix) + std::to_string(seed()));
        std::error_code ec;
        if (fs::create_directory(candidate, ec)) { // false when it exists: not ours
            fs::permissions(candidate, fs::perms::owner_all, ec);
            path_ = std::move(candidate);
            return;
        }
    }
    throw IoError("core::PrivateDir", "cannot create a private directory in " + parent.string(),
                  "check that the directory exists and is writable");
}

PrivateDir::~PrivateDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
}

} // namespace ulsp::core
