#include "cli/session.hpp"

#include "engine/cache/overlay.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/stdio.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/plugin/store.hpp"

#include <ostream>
#include <ranges>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t max_listed_pending = 20;

std::int64_t to_int(std::size_t n) {
    return static_cast<std::int64_t>(n);
}

bool inside_root(const fs::path& relative) {
    return !relative.empty() && *relative.begin() != "..";
}

} // namespace

std::string_view status_name(Exit exit) noexcept {
    switch (exit) {
    case Exit::ok:
        return "ok";
    case Exit::verdict_false:
        return "false";
    case Exit::usage:
        return "usage";
    case Exit::unusable:
        return "unusable";
    case Exit::internal:
        return "error";
    }
    return "error";
}

Session::Session(const Parsed& parsed, const CliEnv& env, std::optional<std::size_t> root_operand)
    : parsed_(parsed), env_(env), data_(doc_.object()) {
    fs::path root = env.cwd;
    if (root_operand && *root_operand < parsed.positional.size()) {
        root = parsed.positional[*root_operand];
    } else if (const auto flag = parsed.value("--root")) {
        root = *flag;
    }
    if (root.is_relative()) {
        root = env.cwd / root;
    }
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        throw VerbFailure(Exit::usage, "workspace '" + root.string() + "' is not a directory",
                          "pass an existing directory");
    }
    root_ = fs::canonical(root);
    cache_dir_ = cache::cache_dir_for(root_, env.cache);
    pool_ = std::make_unique<core::BackgroundPool>(core::default_thread_count());
    registry_ = plugin::load_locked_registry(root_, plugin_store(), {});
}

const analysis::parse::LanguageRegistry& Session::registry() const noexcept {
    return registry_ ? *registry_ : analysis::parse::LanguageRegistry::builtin();
}

fs::path Session::plugin_store() const {
    return cache::cache_base(env_.cache) / "plugins";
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

indexer::IndexOptions Session::options(bool load_cache) {
    cache::ensure_private_dir(cache_dir_);
    if (!log_) {
        core::LogConfig config;
        config.file = cache_dir_ / cache::log_file;
        log_ = std::make_unique<core::Logger>(config, env_.clock);
    }
    indexer::IndexOptions o;
    o.registry = &registry();
    o.pool = pool_.get();
    o.clock = &env_.clock;
    o.log = log_.get();
    o.cache_dir = cache_dir_;
    o.cache_env = env_.cache;
    o.load_cache = load_cache;
    if (const auto base = parsed_.value("--base")) {
        fs::path dir = *base;
        o.base_dir = dir.is_relative() ? env_.cwd / dir : dir;
    }
    return o;
}

indexer::WorkspaceIndex& Session::open_for_update(bool rebuild) {
    index_ = std::make_unique<indexer::WorkspaceIndex>(root_, options(!rebuild));
    if (const auto& discarded = index_->load_report().discarded; !discarded.empty()) {
        env_.err << "ulsp: discarded the cached index (" << discarded << "); rebuilding\n";
    }
    return *index_;
}

void Session::open_checkpoint() {
    std::error_code ec;
    const bool own = fs::exists(cache_dir_ / cache::index_file, ec);
    if (!own && !cache::default_base_dir(root_, env_.cache)) {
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
        throw VerbFailure(Exit::unusable, "no index checkpoint in '" + at.string() + "'",
                          "pass a directory made by `ulsp index snapshot <dir>`");
    }
    auto o = options(true);
    o.cache_dir = at;
    o.base_dir.reset();
    o.auto_base = false;
    o.write_cache = false;
    auto index = std::make_unique<indexer::WorkspaceIndex>(root_, std::move(o));
    if (index->load_report().source == indexer::LoadReport::Source::none) {
        throw VerbFailure(Exit::unusable,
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
                          std::to_string(pending) +
                              " files changed on disk since the last sync; this answer would miss "
                              "them",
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

indexer::WorkspaceIndex& Session::open_for_query() {
    open_checkpoint();
    const auto& load = index_->load_report();
    index_->prefetch_answers(); // decodes while reconcile walks the disk
    index_->reconcile();
    index_->load_answers();
    if (load.source == indexer::LoadReport::Source::none) {
        throw VerbFailure(Exit::unusable,
                          "the index for " + root_.string() + " is unusable: " + load.discarded,
                          "run `ulsp init " + root_.string() + "` to rebuild it");
    }
    return *index_;
}

void Session::attach_index(const indexer::IndexSnapshot& snap, bool counts, bool stats) {
    const auto& status = snap.status();
    pending_ = status.pending;
    const auto obj = doc_.object();
    doc_.set(obj, "root", doc_.string(root_.string()));
    doc_.set(obj, "cache_dir", doc_.string(cache_dir_.string()));
    doc_.set(obj, "epoch", doc_.integer(static_cast<std::int64_t>(status.epoch)));
    doc_.set(obj, "reconciled", doc_.boolean(status.reconciled));
    doc_.set(obj, "pending_files", doc_.integer(static_cast<std::int64_t>(pending_)));
    const auto pending = doc_.array();
    for (const std::string& path : index_->pending() | std::views::take(max_listed_pending)) {
        doc_.push(pending, doc_.string(path));
    }
    doc_.set(obj, "pending", pending);
    if (counts) {
        doc_.set(obj, "files", doc_.integer(static_cast<std::int64_t>(snap.files().size())));
        doc_.set(obj, "symbols", doc_.integer(static_cast<std::int64_t>(snap.symbol_count())));
    }
    if (stats) {
        const auto st = indexer::index_stats(snap, registry());
        doc_.set(obj, "edges", doc_.integer(to_int(st.edges)));
        doc_.set(obj, "parse_errors", doc_.integer(to_int(st.parse_errors)));
        doc_.set(obj, "unparsed", doc_.integer(to_int(st.unparsed)));
        doc_.set(obj, "failed", doc_.integer(to_int(st.failed)));
        const auto languages = doc_.object();
        for (const auto& [id, l] : st.languages) {
            const auto lang = doc_.object();
            if (!l.level.empty()) {
                doc_.set(lang, "level", doc_.string(l.level));
            }
            doc_.set(lang, "files", doc_.integer(to_int(l.files)));
            doc_.set(lang, "symbols", doc_.integer(to_int(l.symbols)));
            doc_.set(lang, "parse_errors", doc_.integer(to_int(l.parse_errors)));
            doc_.set(lang, "unparsed", doc_.integer(to_int(l.unparsed)));
            doc_.set(lang, "failed", doc_.integer(to_int(l.failed)));
            doc_.set(languages, id, lang);
        }
        doc_.set(obj, "languages", languages);
        const auto failures = doc_.array();
        for (const auto& f : st.failures) {
            const auto item = doc_.object();
            doc_.set(item, "path", doc_.string(f.path));
            doc_.set(item, "reason", doc_.string(f.reason));
            doc_.push(failures, item);
        }
        doc_.set(obj, "failures", failures);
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

Exit Session::emit(const Answer& answer) {
    if (json()) {
        const auto env = doc_.object();
        doc_.set(env, "status", doc_.string(status_name(answer.exit)));
        doc_.set(env, "summary", doc_.string(answer.summary));
        doc_.set(env, "data", data_);
        const auto next = doc_.array();
        for (const auto& n : answer.next) {
            doc_.push(next, doc_.string(n));
        }
        doc_.set(env, "next", next);
        env_.out << doc_.write(env) << '\n';
        return answer.exit;
    }
    env_.out << (answer.text.empty() && !answer.raw ? answer.summary + "\n" : answer.text);
    if (pending_ != 0) {
        // Raw output is data (paths for a pipe, an export): the note goes to stderr.
        (answer.raw ? env_.err : env_.out)
            << "note: " << pending_
            << " files changed on disk since the last sync (run `ulsp sync`)\n";
    }
    return answer.exit;
}

} // namespace ulsp::cli
