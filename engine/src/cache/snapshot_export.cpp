#include "engine/cache/snapshot_export.hpp"

#include "engine/cache/location.hpp"

#include <system_error>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr unsigned max_attempts = 16;

/// Link, else copy. False when `from` vanished (a racing checkpoint removed it).
bool place(const fs::path& from, const fs::path& to, bool& linked) {
    std::error_code ec;
    fs::create_hard_link(from, to, ec);
    if (!ec) {
        linked = true;
        return true;
    }
    if (ec == std::errc::no_such_file_or_directory) {
        return false;
    }
    linked = false;
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec == std::errc::no_such_file_or_directory) {
        return false;
    }
    if (ec) {
        throw core::IoError("cache::export_snapshot",
                            "cannot copy '" + from.string() + "' to '" + to.string() +
                                "': " + ec.message(),
                            "check free space and permissions of the snapshot directory");
    }
    return true;
}

} // namespace

SnapshotExport export_snapshot(const fs::path& from, const fs::path& to,
                               const indexer::FactsLookup& base) {
    std::error_code ec;
    if (fs::exists(to, ec) && !fs::is_empty(to, ec)) {
        throw core::ConfigError("cache::export_snapshot",
                                "snapshot directory '" + to.string() + "' is not empty",
                                "pass a new or empty directory");
    }
    ensure_private_dir(to);
    SnapshotExport out;
    for (out.attempts = 1; out.attempts <= max_attempts; ++out.attempts) {
        for (const auto& entry : fs::directory_iterator(to)) {
            fs::remove(entry.path());
        }
        bool linked = true;
        if (!place(from / index_file, to / index_file, linked)) {
            throw CacheRejected("cache::export_snapshot",
                                "no checkpoint in '" + from.string() + "' (run `ulsp init`)");
        }
        const CheckpointReader reader(to);
        const CheckpointMeta& meta = reader.meta();
        std::vector<std::string> parts{meta.graph_file};
        for (const auto& segment : reader.segments()) {
            parts.push_back(segment.file);
        }
        bool complete = true;
        for (const auto& part : parts) {
            bool part_linked = true;
            complete = complete && place(from / part, to / part, part_linked);
            linked = linked && part_linked;
        }
        if (!complete) {
            continue; // a newer checkpoint replaced a part between the links
        }
        // Verify the pair loads as one consistent version before reporting it.
        static_cast<void>(load_checkpoint(to, base));
        out.meta = meta;
        out.linked = linked;
        return out;
    }
    throw core::IoError("cache::export_snapshot",
                        "the source checkpointed " + std::to_string(max_attempts) +
                            " times during the copy",
                        "retry when the writer is quieter");
}

} // namespace ulsp::cache
