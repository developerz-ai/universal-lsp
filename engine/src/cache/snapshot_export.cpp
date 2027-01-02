#include "engine/cache/snapshot_export.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"

#if defined(_WIN32)
#include "cache/checkpoint_lock_win.hpp"
#endif

#include <algorithm>
#include <iterator>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr unsigned max_attempts = 16;
constexpr std::string_view stage_prefix = ".ulsp-tmp-";
constexpr std::string_view lock_name = ".ulsp-tmp-lock";

/// One export into `to` at a time, where the filesystem has locks. Its file goes with it: a
/// snapshot holds an index and no more.
class Alone {
public:
    explicit Alone(const fs::path& to) : file_(to / lock_name) {
        try {
            lock_ = core::FileLock::try_lock(file_);
        } catch (const core::LockRefused&) {
            return; // nothing there is replaced or taken away without it, so it is not needed
        }
        if (!lock_) {
            throw core::FileExists("cache::export_snapshot",
                                   "another snapshot is being made in '" + to.string() + "'",
                                   "pass a directory of its own, or wait until that one is done");
        }
    }

    ~Alone() {
        std::error_code ignored; // it stays then, and is the next one's
        fs::remove(file_, ignored);
    }

    Alone(const Alone&) = delete;
    Alone& operator=(const Alone&) = delete;
    Alone(Alone&&) = delete;
    Alone& operator=(Alone&&) = delete;

    /// Whether it is known that no other export is at work there.
    bool is_known() const noexcept { return lock_.has_value(); }

private:
    fs::path file_;
    std::optional<core::FileLock> lock_;
};

/// What an export leaves in its directory when it is killed: what it was made in, and those parts
/// that had their name already. Which those are says the index that it did not come to move.
struct Leavings {
    std::vector<fs::path> stages;
    std::vector<fs::path> parts;

    bool empty() const noexcept { return stages.empty() && parts.empty(); }
};

/// Throws FileExists when there is anything else in `to`.
Leavings leavings_in(const fs::path& to) {
    Leavings out;
    std::set<std::string> parts;
    std::vector<fs::path> others;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(to, ec)) {
        const auto name = entry.path().filename().string();
        if (name == lock_name) {
            continue;
        }
        std::error_code unseen; // it is no directory then
        if (!name.starts_with(stage_prefix) || !fs::is_directory(entry.symlink_status(unseen))) {
            others.push_back(entry.path());
            continue;
        }
        out.stages.push_back(entry.path());
        try {
            std::ranges::copy(checkpoint_parts(entry.path()), std::inserter(parts, parts.end()));
        } catch (const core::Error&) { // its index never came, or not whole: nothing had a name yet
        }
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
        throw core::IoError("cache::export_snapshot",
                            "cannot list '" + to.string() + "': " + ec.message(),
                            "pass a new directory, or one that you can read");
    }
    for (auto& other : others) {
        if (!parts.contains(other.filename().string())) {
            throw core::FileExists("cache::export_snapshot",
                                   "snapshot directory '" + to.string() + "' is not empty",
                                   "pass a new or empty directory");
        }
        out.parts.push_back(std::move(other));
    }
    return out;
}

/// The stages last: they say which the parts are.
void clear(const Leavings& left) {
    for (const auto* each : {&left.parts, &left.stages}) {
        for (const auto& path : *each) {
            std::error_code ec;
            fs::remove_all(path, ec);
            if (ec) {
                throw core::IoError("cache::export_snapshot",
                                    "cannot remove '" + path.string() +
                                        "', left by a snapshot that was stopped: " + ec.message(),
                                    "remove it, or pass a new directory");
            }
        }
    }
}

/// The directory in `to` that a snapshot is made and read in: only what is whole gets a name that
/// somebody else may use too, and no export takes one of its own away again. This one goes with
/// all that is in it, for a copy that a full disk cut short holds the space.
class Stage {
public:
    explicit Stage(const fs::path& to) {
        std::random_device random;
        dir_ = to / (std::string(stage_prefix) + std::to_string(random()));
        std::error_code ec;
        if (!fs::create_directory(dir_, ec)) {
            throw core::IoError("cache::export_snapshot",
                                "cannot make a directory in '" + to.string() + "': " + ec.message(),
                                "pass a directory that you can write to");
        }
    }

    ~Stage() {
        std::error_code ignored; // it is empty then, or the disk is gone
        fs::remove_all(dir_, ignored);
    }

    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
    Stage(Stage&&) = delete;
    Stage& operator=(Stage&&) = delete;

    const fs::path& path() const noexcept { return dir_; }

    /// Links the file `name` of `from`, else copies it. False when it vanished (a racing checkpoint
    /// removed it).
    bool add(const fs::path& from, const std::string& name, bool& linked) const {
        const fs::path source = from / name;
        const fs::path to = dir_ / name;
        std::error_code ec;
        fs::create_hard_link(source, to, ec);
        linked = !ec;
        if (linked) {
            return true;
        }
        if (ec == std::errc::no_such_file_or_directory) {
            return false;
        }
        const auto part = core::MappedFile::open(source);
        if (!part) {
            if (!fs::exists(source, ec) && !ec) {
                return false;
            }
            throw part.error();
        }
        core::NewFile copy(to);
        copy.write(part.value().view());
        copy.close();
        return true;
    }

private:
    fs::path dir_;
};

} // namespace

SnapshotExport export_snapshot(const fs::path& from, const fs::path& to,
                               const indexer::FactsLookup& base) {
    static_cast<void>(leavings_in(to)); // before anything is written there
    ensure_private_dir(to);
    const Alone alone(to);
    const Leavings left = leavings_in(to);
    if (!left.empty() && !alone.is_known()) {
        throw core::FileExists("cache::export_snapshot",
                               "snapshot directory '" + to.string() +
                                   "' is not empty, and its filesystem has no locks to tell a "
                                   "snapshot that was stopped from one that is being made",
                               "pass a new or empty directory");
    }
    clear(left);
#if defined(_WIN32)
    const detail::CheckpointLock lock(from, false);
#endif
    SnapshotExport out;
    for (out.attempts = 1; out.attempts <= max_attempts; ++out.attempts) {
        const Stage stage(to);
        bool linked = true;
        if (!stage.add(from, index_file, linked)) {
            throw CacheRejected("cache::export_snapshot",
                                "no checkpoint in '" + from.string() + "' (run `ulsp init`)");
        }
        const CheckpointMeta meta = read_meta(stage.path());
        const auto parts = checkpoint_parts(stage.path());
        bool complete = true;
        for (const auto& part : parts) {
            bool part_linked = true;
            complete = complete && stage.add(from, part, part_linked);
            linked = linked && part_linked;
        }
        if (!complete) {
            continue; // a newer checkpoint replaced a part between the links
        }
        // Verify the pair loads as one consistent version before reporting it.
        if (const auto read = load_checkpoint(stage.path(), base); !read.missing_facts.empty()) {
            throw CacheRejected("cache::export_snapshot",
                                "the main index has no facts for " +
                                    std::to_string(read.missing_facts.size()) + " files of '" +
                                    from.string() + "' (run `ulsp init`)");
        }
        // The index last: without it, what is there is no snapshot.
        for (const auto& part : parts) {
            core::publish_new(stage.path() / part, to / part);
        }
        core::publish_new(stage.path() / index_file, to / index_file);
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
