#include "engine/cache/snapshot_export.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/owned_file.hpp"

#if defined(_WIN32)
#include "cache/checkpoint_lock_win.hpp"
#endif

#include <string>
#include <system_error>
#include <vector>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr unsigned max_attempts = 16;

/// What the export has put into `dir`: it goes again when no snapshot came of it, for a copy that a
/// full disk cut short holds the space, and the next try would find a directory that is not empty.
/// Nothing else that is in there by then does, by whatever name.
class Placed {
public:
    explicit Placed(const fs::path& dir) : dir_(dir) {}

    ~Placed() { clear(); }

    Placed(const Placed&) = delete;
    Placed& operator=(const Placed&) = delete;
    Placed(Placed&&) = delete;
    Placed& operator=(Placed&&) = delete;

    /// Links the file `name` of `from`, else copies it. False when it vanished (a racing checkpoint
    /// removed it). Throws FileExists when somebody has put one of that name there: each of the two
    /// ways makes the file or fails, so no look goes before, and what is not made here is not ours.
    bool add(const fs::path& from, const std::string& name, bool& linked) {
        const fs::path source = from / name;
        const fs::path to = dir_ / name;
        std::error_code ec;
        fs::create_hard_link(source, to, ec);
        linked = !ec;
        if (linked) {
            names_.push_back(name);
            return true;
        }
        if (ec == std::errc::no_such_file_or_directory) {
            return false;
        }
        make_empty(to);
        names_.push_back(name);
        fs::copy_file(source, to, fs::copy_options::overwrite_existing, ec);
        if (ec == std::errc::no_such_file_or_directory) {
            return false;
        }
        if (ec) {
            throw core::IoError("cache::export_snapshot",
                                "cannot copy '" + source.string() + "' to '" + to.string() +
                                    "': " + ec.message(),
                                "check free space and permissions of the snapshot directory");
        }
        return true;
    }

    void clear() noexcept {
        for (const std::string& name : names_) {
            std::error_code ignored;
            fs::remove(dir_ / name, ignored);
        }
        names_.clear();
    }

    void done() noexcept { names_.clear(); }

private:
    static void make_empty(const fs::path& to) {
        try {
            core::NewFile(to).close();
        } catch (const core::FileExists&) {
            throw core::FileExists("cache::export_snapshot",
                                   "'" + to.string() + "' was put there meanwhile",
                                   "pass a directory that nobody else writes to");
        }
    }

    const fs::path& dir_;
    std::vector<std::string> names_;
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
    Placed placed(to);
#if defined(_WIN32)
    const detail::CheckpointLock lock(from, false);
#endif
    SnapshotExport out;
    for (out.attempts = 1; out.attempts <= max_attempts; ++out.attempts) {
        placed.clear();
        bool linked = true;
        if (!placed.add(from, index_file, linked)) {
            throw CacheRejected("cache::export_snapshot",
                                "no checkpoint in '" + from.string() + "' (run `ulsp init`)");
        }
        const CheckpointMeta meta = read_meta(to);
        bool complete = true;
        for (const auto& part : checkpoint_parts(to)) {
            bool part_linked = true;
            complete = complete && placed.add(from, part, part_linked);
            linked = linked && part_linked;
        }
        if (!complete) {
            continue; // a newer checkpoint replaced a part between the links
        }
        // Verify the pair loads as one consistent version before reporting it.
        static_cast<void>(load_checkpoint(to, base));
        out.meta = meta;
        out.linked = linked;
        placed.done();
        return out;
    }
    throw core::IoError("cache::export_snapshot",
                        "the source checkpointed " + std::to_string(max_attempts) +
                            " times during the copy",
                        "retry when the writer is quieter");
}

} // namespace ulsp::cache
