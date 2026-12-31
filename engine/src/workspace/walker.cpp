#include "engine/workspace/walker.hpp"

#include "engine/core/one_line.hpp"
#include "workspace/dir_reader.hpp"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <iterator>
#include <mutex>

namespace ulsp::workspace {
namespace {

using detail::DirEntry;
using detail::DirReader;
using detail::EntryKind;
using detail::RootHandle;

struct DirTask {
    std::string rel; // workspace-relative, trailing '/'
    const IgnoreLayer* parent_layer = nullptr;
    bool tracked_only = false; // git ignores it: only what it tracks there
};

/// What one directory task found; merged into the result once, at its end.
struct DirBatch {
    std::vector<WalkedFile> files;
    std::vector<WalkProblem> problems;
    std::vector<DirTask> subdirs;
    std::vector<std::string> left_out;
    std::string dir;
    std::pair<std::string, const IgnoreLayer*> layer;
    std::unique_ptr<IgnoreLayer> owned_layer;
    std::size_t symlinks = 0;
    bool listed = false;
    bool in_part = false; // or not at all
};

/// Shared by every task of one walk; lives on `walk`'s stack. The mutex
/// guards `pending` and the merge into `result` — a handful of pointer moves
/// per directory, never held across I/O. It is the walk's completion barrier:
/// the last task notifies under it, so `walk` cannot return (and destroy this)
/// while a task still touches it.
class WalkState {
public:
    WalkState(const WalkSpec& spec, RootHandle root, core::BackgroundPool& pool,
              std::stop_token stop)
        : spec_(spec), root_(std::move(root)), pool_(pool), stop_(std::move(stop)) {}

    void schedule(DirTask task) {
        {
            const std::scoped_lock lock(mutex_);
            ++pending_;
        }
        pool_.submit(1, [this, task = std::move(task)](const std::stop_token&) { run(task); });
    }

    WalkResult wait() {
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return pending_ == 0; });
        if (failure_) {
            std::rethrow_exception(failure_);
        }
        return std::move(result_);
    }

private:
    void run(const DirTask& task) {
        DirBatch batch;
        std::exception_ptr failure;
        try {
            if (!stop_.stop_requested()) {
                visit(task, batch);
            }
        } catch (...) {
            failure = std::current_exception();
        }
        for (DirTask& sub : batch.subdirs) {
            schedule(std::move(sub));
        }
        const std::scoped_lock lock(mutex_);
        merge(std::move(batch));
        if (failure && !failure_) {
            failure_ = failure;
        }
        if (--pending_ == 0) {
            done_.notify_all();
        }
    }

    void merge(DirBatch&& batch) {
        std::move(batch.files.begin(), batch.files.end(), std::back_inserter(result_.files));
        std::move(batch.problems.begin(), batch.problems.end(),
                  std::back_inserter(result_.problems));
        std::move(batch.left_out.begin(), batch.left_out.end(),
                  std::back_inserter(result_.left_out));
        result_.symlinks_skipped += batch.symlinks;
        if (batch.in_part) {
            result_.unlisted.push_back(batch.dir);
        }
        if (batch.owned_layer) {
            result_.owned_layers.push_back(std::move(batch.owned_layer));
        }
        if (batch.listed) {
            result_.dirs.push_back(std::move(batch.dir));
            result_.layers.push_back(std::move(batch.layer));
        }
    }

    void visit(const DirTask& task, DirBatch& batch) {
        if (spec_.before_list) {
            spec_.before_list(task.rel);
        }
        batch.dir = task.rel;
        auto reader = DirReader::open(root_, task.rel);
        if (!reader) {
            batch.problems.push_back({task.rel, reader.error().problem()});
            batch.in_part = true;
            return;
        }
        const std::string git_dir = spec_.root_prefix + task.rel;
        const IgnoreLayer* layer = task.parent_layer;
        auto gitignore = reader.value().read_gitignore();
        if (task.tracked_only) {
            // Everything below is ignored, whatever a `.gitignore` in there says.
            batch.owned_layer =
                std::make_unique<IgnoreLayer>(IgnoreLayer{layer, IgnoreRules::parse("*", git_dir)});
            layer = batch.owned_layer.get();
        } else if (!gitignore) {
            batch.problems.push_back({task.rel + ".gitignore", gitignore.error().problem()});
        } else if (const std::optional<std::string>& text = gitignore.value(); text) {
            batch.owned_layer = std::make_unique<IgnoreLayer>(
                IgnoreLayer{layer, IgnoreRules::parse(*text, git_dir)});
            layer = batch.owned_layer.get();
        }
        batch.listed = true;
        batch.layer = {git_dir, layer};

        std::string path = git_dir; // reused buffer: git-root-relative entry path
        for (;;) {
            auto next = reader.value().next();
            if (!next) {
                batch.problems.push_back({task.rel, next.error().problem()});
                batch.in_part = true;
                return;
            }
            const std::optional<DirEntry>& listed = next.value();
            if (!listed) {
                return;
            }
            const DirEntry& entry = *listed;
            if (entry.kind == EntryKind::symlink) {
                ++batch.symlinks;
                continue;
            }
            if (entry.kind == EntryKind::other) {
                continue; // FIFOs, sockets, devices: never source
            }
            const bool is_dir = entry.kind == EntryKind::directory;
            path.resize(git_dir.size());
            path += entry.name;
            const Verdict verdict = spec_.config->verdict(layer, *spec_.tracked, path, is_dir);
            if (verdict == Verdict::left_out) {
                batch.left_out.push_back(task.rel + entry.name + (is_dir ? "/" : ""));
            }
            if (verdict == Verdict::left_out || verdict == Verdict::ignored) {
                continue;
            }
            if (entry.unreadable_name) {
                batch.problems.push_back(
                    {task.rel + entry.name, "not indexed: its name is no valid UTF-16"});
                continue;
            }
            if (core::has_control(entry.name)) {
                batch.problems.push_back({core::one_line(task.rel + entry.name),
                                          "not indexed: control characters in its name"});
                continue;
            }
            if (is_dir) {
                batch.subdirs.push_back(
                    {task.rel + entry.name + "/", layer, verdict == Verdict::take_tracked});
                continue;
            }
            if (!spec_.config->wants_file(path)) {
                continue;
            }
            auto stat = reader.value().stat(entry);
            if (!stat) {
                // A directory that may be listed and not entered: its files are there.
                if (!batch.in_part) {
                    batch.problems.push_back({task.rel, stat.error().problem()});
                }
                batch.in_part = true;
            } else if (const std::optional<FileStat>& found = stat.value(); found) {
                batch.files.push_back({task.rel + entry.name, *found});
            }
        }
    }

    const WalkSpec& spec_;
    RootHandle root_;
    core::BackgroundPool& pool_;
    std::stop_token stop_;

    std::mutex mutex_;
    std::condition_variable done_;
    std::size_t pending_ = 0;
    WalkResult result_;
    std::exception_ptr failure_;
};

} // namespace

WalkResult walk(const WalkSpec& spec, core::BackgroundPool& pool, std::stop_token stop) {
    if (spec.config == nullptr || spec.tracked == nullptr) {
        throw core::InvariantError("workspace::walk", "WalkSpec::config or ::tracked is null",
                                   "pass the workspace's; the defaults are Config{} and "
                                   "TrackedFiles{}");
    }
    for (const WalkStart& start : spec.starts) {
        if (!start.dir.empty() && !start.dir.ends_with('/')) {
            throw core::InvariantError("workspace::walk",
                                       "WalkStart::dir '" + start.dir + "' lacks a trailing '/'",
                                       "directories are spelled \"dir/\"; the root is \"\"");
        }
    }
    auto root = RootHandle::open(spec.root);
    if (!root) {
        WalkResult failed;
        failed.problems.push_back({"", root.error().problem()});
        failed.unlisted.emplace_back();
        return failed;
    }
    WalkState state(spec, std::move(root).value(), pool, std::move(stop));
    for (const WalkStart& start : spec.starts) {
        state.schedule({start.dir, start.layer, start.tracked_only});
    }
    WalkResult result = state.wait();
    std::sort(result.files.begin(), result.files.end(),
              [](const WalkedFile& a, const WalkedFile& b) { return a.path < b.path; });
    std::sort(result.dirs.begin(), result.dirs.end());
    return result;
}

} // namespace ulsp::workspace
