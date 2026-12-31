#include "cli/session.hpp"

#include "engine/cache/overlay.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/stdio.hpp"
#include "engine/render/left_out.hpp"
#include "engine/render/stats.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/demand.hpp"
#include "engine/session/workspace_languages.hpp"
#include "engine/version.h"

#include <chrono>
#include <ostream>
#include <ranges>
#include <system_error>
#include <thread>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t max_listed_pending = 20;
/// For an index that another process builds.
constexpr std::chrono::minutes longest_wait{2};
constexpr std::chrono::milliseconds between_looks{50};

bool inside_root(const fs::path& relative) {
    return !relative.empty() && *relative.begin() != "..";
}

/// Whether another process, the daemon, writes the index that belongs there.
bool being_written(const fs::path& cache_dir) {
    std::error_code ec;
    if (!fs::exists(cache_dir / session::writer_lock_file, ec)) {
        return false;
    }
    session::CacheWriterLock lock(cache_dir);
    return !lock.try_acquire();
}

/// Of the pool. A wrong ULSP_MAX_THREADS stops every command but `doctor`, which has a row
/// that says so.
std::size_t threads_for(const Command& command) {
    try {
        return core::default_thread_count();
    } catch (const core::ConfigError&) {
        if (command.verb != "doctor") {
            throw;
        }
        return core::available_threads(nullptr);
    }
}

} // namespace

Session::Session(const Parsed& parsed, const CliEnv& env)
    : parsed_(parsed), env_(env), data_(doc_.object()) {
    std::optional<fs::path> named;
    if (const auto given = parsed.value("--root")) {
        named = *given;
    }
    const auto& operands = parsed.command->operands;
    for (std::size_t i = 0; i < operands.size() && i < parsed.positional.size(); ++i) {
        if (operands[i].workspace) {
            named = parsed.positional[i];
        }
    }
    const fs::path root = named ? env.cwd / *named : env.cwd; // an absolute one replaces cwd
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        throw UsageError("workspace '" + root.string() + "' is not a directory",
                         "pass an existing directory", parsed.command);
    }
    root_ = fs::canonical(root);
    if (!named) {
        const auto workspace = cache::workspace_root_of(root_);
        root_ = workspace.root;
        root_note_ = workspace.note();
        if (workspace.by == cache::WorkspaceRoot::By::repository &&
            parsed.command->verb == "init") {
            root_note_ += "; `ulsp init .` indexes this directory alone";
        }
    }
    cache_dir_ = cache::cache_dir_for(root_, env.cache);
    pool_ = std::make_unique<core::BackgroundPool>(threads_for(*parsed.command));
}

std::string Session::workspace_path(fs::path path) const {
    if (path.is_relative()) {
        path = env_.cwd / path;
    }
    const auto lexical = path.lexically_normal().lexically_relative(root_);
    if (inside_root(lexical)) {
        return core::path_to_utf8(lexical);
    }
    std::error_code ec;
    // Canonicalize the parent to recognize checkout aliases while preserving
    // the final component's identity if the file now has a symlink there.
    const auto parent = fs::weakly_canonical(path.parent_path(), ec);
    if (!ec) {
        const auto named = (parent / path.filename()).lexically_relative(root_);
        if (inside_root(named)) {
            return core::path_to_utf8(named);
        }
    }
    return core::path_to_utf8(lexical.empty() ? path.lexically_normal() : lexical);
}

std::optional<std::string> Session::workspace_source_path(fs::path path) const {
    if (path.is_relative()) {
        path = env_.cwd / path;
    }
    std::error_code error;
    // Follow parent aliases before interpreting '..', and retain the leaf
    // name as written so it must itself identify an indexed source file.
    const auto parent = fs::canonical(path.parent_path(), error);
    if (error) {
        return std::nullopt;
    }
    const auto relative = (parent / path.filename()).lexically_relative(root_);
    return inside_root(relative) ? std::optional(core::path_to_utf8(relative)) : std::nullopt;
}

const std::shared_ptr<const analysis::parse::LanguageRegistry>& Session::languages() {
    if (languages_ == nullptr) {
        languages_ = session::load_workspace_languages(
            root_, cache::plugin_store(env_.cache), analysis::parse::LanguageRegistry::builtin());
    }
    return languages_;
}

void Session::require_project() const {
    if (const auto refused = cache::no_project_in(root_, env_.cache)) {
        throw VerbFailure(Exit::usage, refused->problem, refused->fix);
    }
}

indexer::IndexOptions Session::options(bool load_cache) {
    cache::ensure_private_dir(cache_dir_);
    if (!log_) {
        core::LogConfig config;
        config.file = cache_dir_ / cache::log_file;
        log_ = std::make_unique<core::Logger>(config, env_.clock);
    }
    indexer::IndexOptions o;
    o.registry = languages();
    o.pool = pool_.get();
    o.clock = &env_.clock;
    o.log = log_.get();
    o.cache_dir = cache_dir_;
    o.cache_env = env_.cache;
    o.git_env = env_.git;
    o.load_cache = load_cache;
    if (const auto base = parsed_.value("--base")) {
        fs::path dir = *base;
        o.base_dir = dir.is_relative() ? env_.cwd / dir : dir;
    }
    return o;
}

indexer::IndexOptions Session::options_to_build(bool load_cache) {
    cache::require_writable(cache_dir_); // before every file is read for nothing
    auto o = options(load_cache);
    if (env_.err_is_terminal && !json()) {
        progress_ = std::make_unique<ProgressLine>(env_.err, env_.clock);
        o.progress = [line = progress_.get()](std::size_t done, std::size_t known) {
            line->files(done, known);
        };
    }
    return o;
}

indexer::WorkspaceIndex& Session::open_for_update(bool rebuild) {
    require_project();
    index_ = std::make_unique<indexer::WorkspaceIndex>(root_, options_to_build(!rebuild));
    if (const auto& refused = index_->load_report().base_refused; !refused.empty()) {
        throw VerbFailure(Exit::usage, "--base cannot be used: " + refused,
                          "pass a directory made by `ulsp index snapshot <dir>`, or leave --base "
                          "out");
    }
    if (const auto& discarded = index_->load_report().discarded; !discarded.empty()) {
        env_.err << "ulsp: discarded the cached index (" << discarded << "); rebuilding\n";
    }
    return *index_;
}

void Session::build_after_an_update() {
    require_project();
    const auto left = [this] { return cache::index_before_update(root_, env_.cache); };
    const auto theirs = left();
    if (!theirs) {
        return;
    }
    cache::ensure_private_dir(cache_dir_);
    session::CacheWriterLock lock(cache_dir_);
    if (!lock.try_acquire()) {
        env_.err << "ulsp: waiting for the index of " << root_.string()
                 << ", which another ulsp is building after an update\n";
        for (const auto until = env_.clock.now() + longest_wait; !lock.try_acquire();) {
            if (!left() || env_.clock.now() >= until) {
                return; // open_checkpoint finds it, or says that it is being built
            }
            std::this_thread::sleep_for(between_looks);
        }
        if (!left()) {
            return;
        }
    }
    const auto name = cache::parse_cache_name(theirs->filename().string());
    env_.err << "ulsp: indexing " << root_.string() << " for ulsp " << version_string()
             << ": its index is of " << (name ? name->engine_version : "another version")
             << ", and each version keeps its own\n";
    {
        indexer::WorkspaceIndex index(root_, options_to_build(true));
        index.settle();
        index.checkpoint();
    }
    if (progress_) {
        progress_->clear();
    }
}

void Session::open_checkpoint() {
    require_project(); // or it would be told to run `ulsp init` here
    std::error_code ec;
    const bool own = fs::exists(cache_dir_ / cache::index_file, ec);
    if (!own && !cache::default_base_dir(root_, env_.cache)) {
        if (being_written(cache_dir_)) {
            throw VerbFailure(Exit::unusable,
                              "no index for " + root_.string() +
                                  " yet: a running ulsp is building it",
                              "try again in a moment");
        }
        if (const auto theirs = cache::index_before_update(root_, env_.cache)) {
            throw VerbFailure(Exit::unusable,
                              "no index for " + root_.string() +
                                  " by this version (each ulsp version keeps its own; " +
                                  theirs->filename().string() + " is another's)",
                              "run `ulsp sync " + root_.string() +
                                  "`, or ask: the next question builds it");
        }
        throw VerbFailure(Exit::unusable, "no index for " + root_.string(),
                          "run `ulsp init " + root_.string() + "`");
    }
    index_ = std::make_unique<indexer::WorkspaceIndex>(root_, options(true));
    const auto& load = index_->load_report();
    if (load.source == indexer::LoadReport::Source::none) {
        throw VerbFailure(Exit::unusable,
                          "the index for " + root_.string() + " is unusable" +
                              (load.discarded.empty() ? "" : ": " + load.discarded),
                          "run `ulsp init " + root_.string() + "` to rebuild it");
    }
}

std::unique_ptr<indexer::WorkspaceIndex> Session::open_baseline(const fs::path& dir) {
    const fs::path at = dir.is_relative() ? env_.cwd / dir : dir;
    std::error_code ec;
    if (!fs::exists(at / cache::index_file, ec)) {
        throw VerbFailure(Exit::usage, "no index checkpoint in '" + at.string() + "'",
                          "pass a directory made by `ulsp index snapshot <dir>`");
    }
    auto o = options(true);
    o.cache_dir = at;
    o.base_dir.reset();
    o.auto_base = false;
    o.write_cache = false;
    auto index = std::make_unique<indexer::WorkspaceIndex>(root_, std::move(o));
    if (index->load_report().source == indexer::LoadReport::Source::none) {
        throw VerbFailure(Exit::usage,
                          "the index in '" + at.string() +
                              "' is unusable: " + index->load_report().discarded,
                          "take a new one with `ulsp index snapshot <dir>`");
    }
    index->load_answers();
    return index;
}

void Session::require_fresh(const indexer::IndexSnapshot& snap) {
    const auto pending = snap.status().pending;
    if (pending != 0) {
        throw VerbFailure(Exit::unusable,
                          core::counted(pending, "file") +
                              " changed on disk since the last sync; this answer would miss " +
                              core::plural(pending, "it", "them"),
                          "run `ulsp sync` first");
    }
}

std::string Session::read_input(const std::string& path) const {
    if (path == "-") {
        if (auto text = core::read_stream(env_.in)) {
            return std::move(*text);
        }
        throw VerbFailure(Exit::usage, "cannot read stdin", "pass readable input or a file path");
    }
    fs::path file = path;
    if (file.is_relative()) {
        file = env_.cwd / file;
    }
    if (auto text = core::read_file(file)) {
        return std::move(*text);
    }
    throw VerbFailure(Exit::usage, "cannot read '" + file.string() + "'",
                      "pass a readable file, or - for stdin");
}

indexer::WorkspaceIndex& Session::open_warm() {
    open_checkpoint();
    index_->load_answers();
    return *index_;
}

indexer::WorkspaceIndex& Session::open_for_status() {
    open_checkpoint();
    index_->reconcile();
    return *index_;
}

void Session::require_loaded() const {
    const auto& load = index_->load_report();
    if (load.source == indexer::LoadReport::Source::none) {
        throw VerbFailure(Exit::unusable,
                          "the index for " + root_.string() + " is unusable: " + load.discarded,
                          "run `ulsp init " + root_.string() + "` to rebuild it");
    }
}

session::Demand Session::operands() const {
    session::Demand asked{.paths = parsed_.positional, .query = {}};
    for (const auto& word : parsed_.positional) {
        asked.query += (asked.query.empty() ? "" : " ") + word;
    }
    return asked;
}

indexer::WorkspaceIndex& Session::open_for_question(const session::Demand& asked) {
    open_for_query();
    session::PathSet wanted = index_->pending();
    if (wanted.size() > taken_in_at_once) {
        const std::vector<std::string> pending(wanted.begin(), wanted.end());
        wanted = session::select_seed(pending, root_, asked, {}, *languages(), *pool_, {});
    }
    if (!wanted.empty()) {
        index_->integrate_unsaved(wanted);
        require_loaded();
    }
    return *index_;
}

indexer::WorkspaceIndex& Session::open_for_query() {
    build_after_an_update();
    return open_as_it_is();
}

indexer::WorkspaceIndex& Session::open_as_it_is() {
    open_checkpoint();
    const auto& load = index_->load_report();
    index_->prefetch_answers(); // decodes while reconcile walks the disk
    index_->reconcile();
    index_->load_answers();
    if (load.source == indexer::LoadReport::Source::base) {
        index_->drop_gone(); // files of the other checkout that this one never had
    }
    require_loaded();
    return *index_;
}

void Session::attach_index(const indexer::IndexSnapshot& snap, bool counts, bool stats) {
    const auto& status = snap.status();
    pending_ = status.pending;
    left_out_ = render::left_out_note(status);
    unreadable_ = render::unreadable_note(status);
    const auto obj = doc_.object();
    doc_.set(obj, "root", doc_.path(root_));
    doc_.set(obj, "cache_dir", doc_.path(cache_dir_));
    doc_.set(obj, "epoch", doc_.integer(static_cast<std::int64_t>(status.epoch)));
    doc_.set(obj, "reconciled", doc_.boolean(status.reconciled));
    doc_.set(obj, "pending_files", doc_.integer(static_cast<std::int64_t>(pending_)));
    const auto pending = doc_.array();
    for (const std::string& path : index_->pending() | std::views::take(max_listed_pending)) {
        doc_.push(pending, doc_.string(path));
    }
    doc_.set(obj, "pending", pending);
    render::set_left_out(doc_, obj, status);
    if (counts) {
        doc_.set(obj, "files", doc_.integer(static_cast<std::int64_t>(snap.files().size())));
        doc_.set(obj, "symbols", doc_.integer(static_cast<std::int64_t>(snap.symbol_count())));
    }
    if (stats) {
        render::set_stats(doc_, obj, indexer::index_stats(snap, snap.languages()));
    }
    if (index_) {
        const auto ms = [](std::chrono::nanoseconds d) {
            return static_cast<std::int64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
        };
        const auto& load = index_->load_report();
        const auto timing = doc_.object();
        doc_.set(timing, "open_ms", doc_.integer(ms(load.elapsed)));
        doc_.set(timing, "decode_ms", doc_.integer(ms(load.decode)));
        doc_.set(timing, "publish_ms", doc_.integer(ms(load.publish)));
        doc_.set(obj, "load", timing);
    }
    doc_.set(data_, "index", obj);
}

std::vector<std::string> Session::unseen(Unseen what) const {
    std::vector<std::string> out;
    if (pending_ != 0) {
        out.push_back(core::counted(pending_, "file") +
                      " changed on disk since the last sync (run `ulsp sync`)");
    }
    const auto add = [&](bool wanted, const std::string& note) {
        if (wanted && !note.empty()) {
            out.push_back(note + " (`ulsp status` says why)");
        }
    };
    add(what == Unseen::all, left_out_);
    add(what != Unseen::pending, unreadable_);
    return out;
}

std::function<void(std::size_t, std::size_t)> Session::show_reading() {
    if (!env_.err_is_terminal || json()) {
        return nullptr;
    }
    progress_ = std::make_unique<ProgressLine>(env_.err, env_.clock);
    return
        [line = progress_.get()](std::size_t file, std::size_t files) { line->names(file, files); };
}

Exit Session::emit(const Answer& answer) {
    if (progress_) {
        progress_->clear();
    }
    if (json()) {
        // Beside `data.index`: who reads the summary alone must not take "0 callers" of an
        // index that lacks files for a fact. What is left out has its fields there.
        Answer whole = answer;
        for (const std::string& note : unseen(Unseen::but_left_out)) {
            whole.summary += "; " + note;
        }
        env_.out << envelope(doc_, whole, data_);
        return answer.exit;
    }
    env_.out << (answer.text.empty() && !answer.raw ? answer.summary + "\n" : answer.text);
    // Raw output is data (paths for a pipe, an export): a note goes to stderr.
    std::ostream& notes = answer.raw ? env_.err : env_.out;
    for (const std::string& note : unseen(answer.lists_left_out ? Unseen::pending : Unseen::all)) {
        notes << "note: " << note << "\n";
    }
    if (!root_note_.empty()) { // never on stdout: `sync` prints one promised line there
        env_.err << "note: " << root_note_ << "\n";
    }
    return answer.exit;
}

} // namespace ulsp::cli
