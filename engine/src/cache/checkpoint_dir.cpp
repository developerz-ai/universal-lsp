#include "cache/checkpoint_dir.hpp"

#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"

#include <algorithm>
#include <exception>
#include <limits>
#include <string>
#include <system_error>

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

fs::path facts_file(const fs::path& dir, std::uint64_t sequence) {
    return dir / ("facts-" + std::to_string(sequence) + ".ulf");
}

fs::path pack_file(const fs::path& dir, std::uint64_t sequence) {
    return dir / ("pack-" + std::to_string(sequence) + ".ulp");
}

} // namespace

NewParts::~NewParts() {
    if (kept_) {
        return;
    }
    try {
        // A rename can have happened and be reported as failed: a file server's answer got lost.
        if (newest_sequence(dir_) != sequence_) {
            std::error_code ignored;
            fs::remove(facts_file(dir_, sequence_), ignored);
            fs::remove(pack_file(dir_, sequence_), ignored);
        }
    } catch (const std::exception&) {
        return; // the next checkpoint removes what no index names
    }
}

WriterLock lock_writer(const fs::path& dir) {
#if defined(_WIN32)
    return {dir, true};
#else
    return core::FileLock::lock(dir / "lock");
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
        ++sequence;
        if (!fs::exists(fs::symlink_status(facts_file(dir, sequence))) &&
            !fs::exists(fs::symlink_status(pack_file(dir, sequence)))) {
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
