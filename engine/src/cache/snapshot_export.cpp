#include "engine/cache/snapshot_export.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"

#if defined(_WIN32)
#include "cache/checkpoint_lock_win.hpp"
#endif

#include <random>
#include <string>
#include <system_error>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr unsigned max_attempts = 16;

/// The directory in `to` that a snapshot is made and read in: only what is whole gets a name that
/// somebody else may use too, and no such name is ever taken away again. This one goes with all
/// that is in it, for a copy that a full disk cut short holds the space.
class Stage {
public:
    explicit Stage(const fs::path& to) {
        std::random_device random;
        dir_ = to / (".ulsp-tmp-" + std::to_string(random()));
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
    std::error_code ec;
    if (fs::exists(to, ec) && !fs::is_empty(to, ec)) {
        throw core::FileExists("cache::export_snapshot",
                               "snapshot directory '" + to.string() + "' is not empty",
                               "pass a new or empty directory");
    }
    ensure_private_dir(to);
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
