#include "lsp/diagnostics.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "analysis/types/infer.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/architecture.hpp"
#include "lsp/features.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// The longest the owner sleeps between looks at the clock: a FakeClock
/// moves without notifying anyone.
constexpr std::chrono::milliseconds max_nap{20};

/// `text` on one line, at most 24 bytes (whole UTF-8 characters).
std::string excerpt(std::string_view text) {
    std::size_t end = 0;
    while (end < text.size() && text[end] != '\n' && text[end] != '\r') {
        const auto lead = static_cast<unsigned char>(text[end]);
        const std::size_t width = lead < 0xC0U ? 1 : lead < 0xE0U ? 2 : lead < 0xF0U ? 3 : 4;
        if (end + width > 24 || end + width > text.size()) {
            break;
        }
        end += width;
    }
    return std::string(text.substr(0, end));
}

} // namespace

std::vector<SyntaxError> syntax_errors(const DocView& view, std::size_t limit) {
    std::vector<SyntaxError> errors;
    const auto tree = view.tree();
    if (!tree) {
        return errors;
    }
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree.get()));
    bool descend = true;
    while (errors.size() < limit) {
        const TSNode node = cursor.node();
        bool children = descend;
        if (descend && ts_node_is_missing(node)) {
            const std::uint32_t at = ts_node_start_byte(node);
            errors.push_back(
                {at, at, "syntax error: missing `" + std::string(ts_node_type(node)) + "`"});
        } else if (descend && ts_node_is_error(node)) {
            const std::uint32_t begin = ts_node_start_byte(node);
            const std::uint32_t end = ts_node_end_byte(node);
            const std::string_view text = std::string_view(view.text()).substr(begin, end - begin);
            errors.push_back({begin, end, "syntax error: unexpected `" + excerpt(text) + "`"});
            children = false; // one report per ERROR node, not per token in it
        }
        if (children && ts_node_has_error(node) && ts_tree_cursor_goto_first_child(cursor.get())) {
            descend = true;
            continue;
        }
        if (ts_tree_cursor_goto_next_sibling(cursor.get())) {
            descend = true;
            continue;
        }
        if (!ts_tree_cursor_goto_parent(cursor.get())) {
            break;
        }
        descend = false;
    }
    return errors;
}

rpc::MutVal diagnostic_items(rpc::MutDoc& out, const DocView& view, text::PositionEncoding encoding,
                             const std::vector<IndexDiagnostic>& extra) {
    rpc::MutVal list = out.array();
    for (const SyntaxError& error : syntax_errors(view)) {
        rpc::MutVal diagnostic = out.object();
        out.set(diagnostic, "range",
                range_json(out, view.locator(), error.begin, error.end, encoding));
        out.set(diagnostic, "severity", out.integer(1));
        out.set(diagnostic, "source", out.string("ulsp"));
        out.set(diagnostic, "code", out.string("syntax"));
        out.set(diagnostic, "message", out.string(error.message));
        out.push(list, diagnostic);
    }
    for (const IndexDiagnostic& d : extra) {
        rpc::MutVal diagnostic = out.object();
        out.set(diagnostic, "range", range_json(out, view.locator(), d.begin, d.end, encoding));
        out.set(diagnostic, "severity", out.integer(d.severity));
        out.set(diagnostic, "source", out.string("ulsp"));
        out.set(diagnostic, "code", out.string(d.code));
        out.set(diagnostic, "message", out.string(d.message));
        out.push(list, diagnostic);
    }
    return list;
}

rpc::MutVal diagnostics_params(rpc::MutDoc& out, const DocView& view,
                               text::PositionEncoding encoding,
                               const std::vector<IndexDiagnostic>& extra) {
    rpc::MutVal params = out.object();
    out.set(params, "uri", out.string(view.uri()));
    out.set(params, "version", out.integer(view.version()));
    out.set(params, "diagnostics", diagnostic_items(out, view, encoding, extra));
    return params;
}

std::vector<IndexDiagnostic> type_diagnostics(const DocView& view, const std::stop_token& stop) {
    std::vector<IndexDiagnostic> out;
    if (const auto types = infer_types(view, stop)) {
        for (const auto& found : types->diagnostics()) {
            out.push_back({found.span.begin, found.span.end, 2, found.code, found.message});
        }
    }
    return out;
}

namespace {

/// `spec`, imported from `from`, names `target` (workspace-relative): a
/// relative spec resolved against `from`'s directory, or a module path
/// (`pkg.store`, `crate::store`) ending in the target's extensionless path.
bool names_file(std::string_view from, std::string_view spec, std::string_view target) {
    namespace fs = std::filesystem;
    fs::path stem = core::path_from_utf8(target);
    stem.replace_extension();
    const std::string want = core::path_to_utf8(stem);
    if (spec.starts_with('.')) {
        const fs::path written =
            (core::path_from_utf8(from).parent_path() / core::path_from_utf8(spec))
                .lexically_normal();
        const std::string got = core::path_to_utf8(written);
        if (!written.has_extension()) {
            return got == want || got + "/index" == want;
        }
        // An extension names that file — except a JS one, which TypeScript's
        // ESM imports write for the .ts source (`./main.js` is main.ts).
        const std::string ext = core::path_to_utf8(written.extension());
        const bool js = ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs";
        fs::path got_stem = written;
        got_stem.replace_extension();
        return got == target || (js && core::path_to_utf8(got_stem) == want);
    }
    std::string path(spec);
    for (const std::string_view sep : {"::", "."}) {
        for (auto at = path.find(sep); at != std::string::npos; at = path.find(sep, at + 1)) {
            path.replace(at, sep.size(), "/");
        }
    }
    return want == path || want.ends_with("/" + path);
}

} // namespace

std::vector<IndexDiagnostic> layer_diagnostics(const DocView& view,
                                               const indexer::IndexSnapshot& snap,
                                               const std::filesystem::path& root,
                                               std::string_view relative) {
    std::vector<IndexDiagnostic> out;
    const auto file = snap.file_index(relative);
    const std::string& text = view.text();
    // The violations are the index's: on a buffer that differs from what was
    // indexed they would point at the wrong lines, or at code already gone.
    if (!file || core::hash128(text) != snap.files()[*file]->content) {
        return out;
    }
    std::optional<workspace::Config> config;
    try {
        config = workspace::Config::load(root, "");
    } catch (const core::Error& e) {
        // A broken or unreadable ulsp.toml is the config's problem: say so once, and never
        // hold back this document's syntax diagnostics for it.
        out.push_back(
            {0, 0, 3, "layer-config", std::string("layer rules not checked: ") + e.what()});
        return out;
    }
    const auto& facts = snap.files()[*file]->extracted;
    for (const auto& v : indexer::layer_violations(snap, *config, file)) {
        const auto from = indexer::view(snap, v.from);
        const auto to = indexer::view(snap, v.to);
        std::size_t begin = 0;
        std::size_t end = 0;
        if (!from.row && facts) {
            // A file-level import: the statement whose spec resolves to the
            // target file — `./app/main` for src/app/main.ts, never the
            // allowed `./util/main` that shares its stem.
            const auto& imports = facts->facts().imports;
            for (std::size_t i = 0; i < imports.size(); ++i) {
                const auto spec = std::string_view(facts->facts().strings)
                                      .substr(imports.spec[i].offset, imports.spec[i].length);
                if (names_file(relative, spec, to.path)) {
                    begin = imports.range[i].bytes.begin;
                    end = imports.range[i].bytes.end;
                    break;
                }
            }
        }
        if (end == 0) {
            // A definition: its first line.
            for (std::uint32_t line = 1; line < std::max<std::uint32_t>(from.line, 1U); ++line) {
                const auto nl = text.find('\n', begin);
                if (nl == std::string::npos) {
                    break;
                }
                begin = nl + 1;
            }
            end = std::min(text.find('\n', begin), text.size());
        }
        out.push_back({static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end), 2,
                       "layer",
                       "layer `" + v.from_layer + "` may not use `" + v.to_layer +
                           "`: " + (from.name.empty() ? from.path : from.name) + " " +
                           std::string(analysis::graph::to_string(v.edge.kind)) + " " +
                           (to.name.empty() ? to.path : to.name) + " (" + to.path +
                           (to.line == 0 ? "" : ":" + std::to_string(to.line)) +
                           "); see ulsp.toml [layers]"});
    }
    return out;
}

DiagnosticsPublisher::DiagnosticsPublisher(const core::Clock& clock,
                                           std::chrono::milliseconds delay, Publish publish)
    : clock_(clock), delay_(delay), publish_(std::move(publish)) {
    task_ = owner_.submit(0, [this](const std::stop_token& stop) { run(stop); });
}

DiagnosticsPublisher::~DiagnosticsPublisher() {
    task_.cancel();
}

void DiagnosticsPublisher::schedule(ViewPtr view) {
    {
        const std::scoped_lock lock(wake_->mutex);
        const auto due = clock_.now() + delay_;
        std::string uri = view->uri();
        owed_.erase(uri);
        pending_.insert_or_assign(std::move(uri), Pending{std::move(view), due, std::nullopt});
        ++wake_->generation;
    }
    wake_->changed.notify_all();
}

void DiagnosticsPublisher::forget(const std::string& uri) {
    const std::scoped_lock lock(wake_->mutex);
    drop(uri);
}

void DiagnosticsPublisher::drop(const std::string& uri) {
    pending_.erase(uri);
    owed_.erase(uri);
    std::erase(unopened_, uri);
    if (publishing_ == uri) {
        publishing_.reset();
    }
}

std::uint64_t DiagnosticsPublisher::events() const {
    const std::scoped_lock lock(wake_->mutex);
    return wake_->events;
}

void DiagnosticsPublisher::told(ViewPtr view, Told told, std::uint64_t seen) {
    {
        const std::scoped_lock lock(wake_->mutex);
        const bool late = seen != wake_->events; // the owner may be past what came since
        std::string uri = view->uri();
        pending_.erase(uri);
        owed_.erase(uri);
        std::erase(unopened_, uri);
        if (!view->client_version()) {
            unopened_.push_back(uri);
        }
        if (unopened_.size() > most_unopened) {
            drop(std::string(unopened_.front()));
        }
        (late ? pending_ : owed_)
            .emplace(std::move(uri), Pending{std::move(view), wake_->due, std::move(told)});
        ++wake_->generation;
    }
    wake_->changed.notify_all();
}

void DiagnosticsPublisher::look_again() {
    {
        const std::scoped_lock lock(wake_->mutex);
        wake_->due = clock_.now() + delay_;
        ++wake_->events;
        ++wake_->generation;
    }
    wake_->changed.notify_all();
}

void DiagnosticsPublisher::forget_all() {
    const std::scoped_lock lock(wake_->mutex);
    pending_.clear();
    owed_.clear();
    unopened_.clear();
    publishing_.reset();
}

std::function<void()> DiagnosticsPublisher::index_completed() const {
    return [wake = wake_] {
        {
            const std::scoped_lock lock(wake->mutex);
            ++wake->events;
            ++wake->generation;
        }
        wake->changed.notify_all();
    };
}

void DiagnosticsPublisher::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        Pending ready;
        {
            std::unique_lock lock(wake_->mutex);
            const std::uint64_t seen = wake_->generation;
            const auto woken = [&] { return wake_->generation != seen; };
            const auto now = clock_.now();
            if (events_ != wake_->events) {
                events_ = wake_->events;
                pending_.merge(owed_); // `schedule` and `told` leave none in both
                for (auto& [uri, pending] : pending_) {
                    if (pending.before) {
                        pending.due = wake_->due;
                    }
                }
            }
            if (pending_.empty()) {
                wake_->changed.wait(lock, stop, woken);
                continue;
            }
            const auto earliest = std::min_element(
                pending_.begin(), pending_.end(),
                [](const auto& a, const auto& b) { return a.second.due < b.second.due; });
            if (earliest->second.due > now) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                    earliest->second.due - now);
                wake_->changed.wait_for(
                    lock, stop, std::clamp(left, std::chrono::milliseconds{1}, max_nap), woken);
                continue;
            }
            ready = std::move(earliest->second);
            pending_.erase(earliest);
            publishing_ = ready.view->uri();
        }
        ready.before = publish_(*ready.view, ready.before ? &*ready.before : nullptr, stop);
        const std::scoped_lock lock(wake_->mutex);
        const bool wanted = std::exchange(publishing_, std::nullopt).has_value();
        if (ready.before && wanted) {
            const auto& uri = ready.view->uri();
            if (!pending_.contains(uri) && !owed_.contains(uri)) { // else a newer version comes
                owed_.insert_or_assign(ready.view->uri(), std::move(ready));
            }
        }
    }
}

} // namespace ulsp::lsp::detail
