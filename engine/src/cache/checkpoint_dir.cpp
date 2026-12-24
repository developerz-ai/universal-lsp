#include "cache/checkpoint_dir.hpp"

#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#endif

namespace ulsp::cache::detail {
namespace {

namespace fs = std::filesystem;

std::uint64_t newest_sequence(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir / index_file, ec)) {
        return 0;
    }
    try {
        return read_meta(dir).sequence;
    } catch (const CacheRejected&) {
        return 0; // a corrupt checkpoint is about to be replaced: its number is moot
    }
}

} // namespace

WriterLock lock_writer(const fs::path& dir) {
#if defined(_WIN32)
    return {dir, true};
#else
    const fs::path path = dir / "lock";
    core::UniqueFd fd(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600));
    if (!fd.valid() || ::flock(fd.get(), LOCK_EX) != 0) {
        throw core::IoError("cache::lock_writer", "cannot lock '" + path.string() + "'",
                            "check permissions of the cache directory");
    }
    return fd;
#endif
}

std::uint64_t next_sequence(const fs::path& dir, std::uint64_t requested) {
    // Cache parts can outlive an interrupted publish or an older index layout.
    // Keep every existing part intact until the new index names its replacement.
    for (auto sequence = std::max(newest_sequence(dir), requested == 0 ? 0 : requested - 1);;) {
        if (sequence == std::numeric_limits<std::uint64_t>::max()) {
            throw core::IoError("cache::write_checkpoint", "checkpoint sequence exhausted",
                                "remove the cache directory and rebuild the index");
        }
        const auto suffix = std::to_string(++sequence);
        if (!fs::exists(fs::symlink_status(dir / ("facts-" + suffix + ".ulf"))) &&
            !fs::exists(fs::symlink_status(dir / ("pack-" + suffix + ".ulp")))) {
            return sequence;
        }
    }
}

void remove_stale(const fs::path& dir, const std::vector<FactsSegment>& segments,
                  const PackIndex& packs) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        // Graph files are what caches before ulix format 5 kept beside index.ulix.
        const bool stale_graph = name.starts_with("graph-");
        const bool stale_facts =
            name.starts_with("facts-") &&
            std::none_of(segments.begin(), segments.end(),
                         [&](const FactsSegment& s) { return s.file == name; });
        const bool stale_pack = name.starts_with("pack-") &&
                                std::none_of(packs.packs.begin(), packs.packs.end(),
                                             [&](const PackFile& p) { return p.file == name; });
        const bool stale_tmp = name.ends_with(".tmp");
        if (stale_graph || stale_facts || stale_pack || stale_tmp) {
            std::error_code ignored; // a concurrent snapshot may hold a link: harmless
            fs::remove(entry.path(), ignored);
        }
    }
}

} // namespace ulsp::cache::detail
