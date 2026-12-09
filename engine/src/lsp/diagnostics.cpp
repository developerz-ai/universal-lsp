#include "lsp/diagnostics.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "analysis/types/infer.hpp"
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

rpc::MutVal diagnostics_params(rpc::MutDoc& out, const DocView& view,
                               text::PositionEncoding encoding) {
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
    // Tier 3: only what the type engine is certain of (none beside a syntax
    // error: infer() reports nothing for a tree with one).
    if (const auto types = infer_types(view, {})) {
        for (const auto& found : types->diagnostics()) {
            rpc::MutVal diagnostic = out.object();
            out.set(diagnostic, "range",
                    range_json(out, view.locator(), found.span.begin, found.span.end, encoding));
            out.set(diagnostic, "severity", out.integer(2));
            out.set(diagnostic, "source", out.string("ulsp"));
            out.set(diagnostic, "code", out.string(found.code));
            out.set(diagnostic, "message", out.string(found.message));
            out.push(list, diagnostic);
        }
    }
    rpc::MutVal params = out.object();
    out.set(params, "uri", out.string(view.uri()));
    out.set(params, "version", out.integer(view.version()));
    out.set(params, "diagnostics", list);
    return params;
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
        const std::scoped_lock lock(mutex_);
        const auto due = clock_.now() + delay_;
        std::string uri = view->uri();
        pending_.insert_or_assign(std::move(uri), Pending{std::move(view), due});
        ++generation_;
    }
    wake_.notify_all();
}

void DiagnosticsPublisher::forget(const std::string& uri) {
    const std::scoped_lock lock(mutex_);
    pending_.erase(uri);
}

void DiagnosticsPublisher::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        ViewPtr ready;
        {
            std::unique_lock lock(mutex_);
            const std::uint64_t seen = generation_;
            if (pending_.empty()) {
                wake_.wait(lock, stop, [&] { return generation_ != seen; });
                continue;
            }
            const auto earliest = std::min_element(
                pending_.begin(), pending_.end(),
                [](const auto& a, const auto& b) { return a.second.due < b.second.due; });
            const auto now = clock_.now();
            if (earliest->second.due > now) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                    earliest->second.due - now);
                wake_.wait_for(lock, stop, std::clamp(left, std::chrono::milliseconds{1}, max_nap),
                               [&] { return generation_ != seen; });
                continue;
            }
            ready = std::move(earliest->second.view);
            pending_.erase(earliest);
        }
        publish_(*ready);
    }
}

} // namespace ulsp::lsp::detail
