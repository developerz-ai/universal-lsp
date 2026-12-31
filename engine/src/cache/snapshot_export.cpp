#include "engine/cache/snapshot_export.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/owned_file.hpp"

#if defined(_WIN32)
#include "cache/checkpoint_lock_win.hpp"
#endif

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

/// Empties `dir` again when no snapshot came of it: a copy that a full disk cut short holds the
/// space, and the next try would find a directory that is not empty.
class Unfinished {
public:
    explicit Unfinished(const fs::path& dir) : dir_(dir) {}

    ~Unfinished() {
        std::error_code ec;
        for (fs::directory_iterator it(dir_, ec), end; !ec && !done_ && it != end;
             it.increment(ec)) {
            std::error_code ignored;
            fs::remove(it->path(), ignored);
        }
    }

    Unfinished(const Unfinished&) = delete;
    Unfinished& operator=(const Unfinished&) = delete;
    Unfinished(Unfinished&&) = delete;
    Unfinished& operator=(Unfinished&&) = delete;

    void done() noexcept { done_ = true; }

private:
    const fs::path& dir_;
    bool done_ = false;
};

} // namespace

SnapshotExport export_snapshot(const fs::path& from, const fs::path& to,
                               const indexer::FactsLookup& base) {
    std::error_code ec;
    if (fs::exists(to, ec) && !fs::is_empty(to, ec)) {
        throw core::FileExists("cache::export_snapshot",
                               "snapshot directory '" + to.string() + "' is not empty",
                               "pass a new or empty directory");
    }
    ensure_private_dir(to);
    Unfinished unfinished(to); // it was empty: what is in there from now on is ours
#if defined(_WIN32)
    const detail::CheckpointLock lock(from, false);
#endif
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
        const CheckpointMeta meta = read_meta(to);
        bool complete = true;
        for (const auto& part : checkpoint_parts(to)) {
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
        unfinished.done();
        return out;
    }
    throw core::IoError("cache::export_snapshot",
                        "the source checkpointed " + std::to_string(max_attempts) +
                            " times during the copy",
                        "retry when the writer is quieter");
}

} // namespace ulsp::cache
