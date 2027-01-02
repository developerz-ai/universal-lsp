#include "engine/edit/text_edit.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/edit/closed_places.hpp"
#include "staged_write.hpp"
#include "staging_record.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;

void sort_checked(std::vector<TextEdit>& edits, std::size_t size) {
    std::stable_sort(edits.begin(), edits.end(),
                     [](const TextEdit& a, const TextEdit& b) { return a.begin < b.begin; });
    for (std::size_t i = 0; i < edits.size(); ++i) {
        if (edits[i].begin > edits[i].end || edits[i].end > size ||
            (i != 0 && edits[i].begin < edits[i - 1].end)) {
            throw core::InvariantError(
                "edit::apply_edits",
                "edit " + std::to_string(i) + " [" + std::to_string(edits[i].begin) + ", " +
                    std::to_string(edits[i].end) + ") overlaps another or passes the end (" +
                    std::to_string(size) + " bytes)",
                "fix the edit planner: edits must be disjoint and in range");
        }
    }
}

std::vector<std::string_view> split_lines(std::string_view s) {
    std::vector<std::string_view> out;
    while (!s.empty()) {
        const auto nl = s.find('\n');
        out.push_back(s.substr(0, nl));
        s.remove_prefix(nl == std::string_view::npos ? s.size() : nl + 1);
    }
    return out;
}

struct Cluster {
    std::size_t first = 0; // 0-based old lines, inclusive
    std::size_t last = 0;
    std::string replacement;
};

} // namespace

std::string apply_edits(std::string_view text, std::vector<TextEdit> edits) {
    sort_checked(edits, text.size());
    std::string out;
    std::size_t at = 0;
    for (const auto& e : edits) {
        out.append(text.substr(at, e.begin - at));
        out += e.text;
        at = e.end;
    }
    out.append(text.substr(at));
    return out;
}

std::string unified_diff(std::string_view path, std::string_view before,
                         std::vector<TextEdit> edits) {
    sort_checked(edits, before.size());
    std::vector<std::size_t> starts{0};
    for (std::size_t i = 0; i + 1 < before.size(); ++i) {
        if (before[i] == '\n') {
            starts.push_back(i + 1);
        }
    }
    const auto line_of = [&](std::size_t byte) {
        return static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), byte) -
                                        starts.begin()) -
               1;
    };
    const auto line_end = [&](std::size_t line) {
        return line + 1 < starts.size() ? starts[line + 1] : before.size();
    };
    std::vector<Cluster> clusters;
    std::size_t cursor = 0; // bytes of `before` consumed into the current cluster
    for (const auto& e : edits) {
        const std::size_t first = line_of(e.begin);
        const std::size_t last = line_of(e.end > e.begin ? e.end - 1 : e.begin);
        if (clusters.empty() || first > clusters.back().last) {
            if (!clusters.empty()) {
                clusters.back().replacement.append(
                    before.substr(cursor, line_end(clusters.back().last) - cursor));
            }
            clusters.push_back({first, last, {}});
            cursor = starts[first];
        }
        Cluster& c = clusters.back();
        c.last = std::max(c.last, last);
        c.replacement.append(before.substr(cursor, e.begin - cursor));
        c.replacement += e.text;
        cursor = e.end;
    }
    if (clusters.empty()) {
        return {};
    }
    clusters.back().replacement.append(
        before.substr(cursor, line_end(clusters.back().last) - cursor));

    const auto old_lines = split_lines(before);
    const std::size_t n = old_lines.size();
    constexpr std::size_t context = 3;
    std::string out = "--- a/" + std::string(path) + "\n+++ b/" + std::string(path) + "\n";
    std::ptrdiff_t delta = 0;
    std::size_t i = 0;
    bool changed = false;
    while (i < clusters.size()) {
        std::size_t j = i;
        while (j + 1 < clusters.size() &&
               clusters[j + 1].first <= clusters[j].last + 2 * context + 1) {
            ++j;
        }
        const std::size_t from = clusters[i].first > context ? clusters[i].first - context : 0;
        const std::size_t to = std::min(n == 0 ? 0 : n - 1, clusters[j].last + context);
        std::string body;
        std::size_t old_count = 0;
        std::size_t new_count = 0;
        std::size_t at = from;
        for (std::size_t c = i; c <= j; ++c) {
            for (; at < clusters[c].first; ++at, ++old_count, ++new_count) {
                body += " " + std::string(old_lines[at]) + "\n";
            }
            const auto fresh = split_lines(clusters[c].replacement);
            const auto lo = static_cast<std::ptrdiff_t>(std::min(clusters[c].first, n));
            const auto hi = static_cast<std::ptrdiff_t>(std::min(clusters[c].last + 1, n));
            const std::vector<std::string_view> old(old_lines.begin() + lo, old_lines.begin() + hi);
            changed = changed || old != fresh;
            for (const auto l : old) {
                body += "-" + std::string(l) + "\n";
            }
            for (const auto l : fresh) {
                body += "+" + std::string(l) + "\n";
            }
            old_count += old.size();
            new_count += fresh.size();
            at = clusters[c].last + 1;
        }
        for (; at <= to && at < n; ++at, ++old_count, ++new_count) {
            body += " " + std::string(old_lines[at]) + "\n";
        }
        const auto old_start = static_cast<std::ptrdiff_t>(from) + 1;
        const auto new_start = old_start + delta;
        out += "@@ -" + std::to_string(old_count == 0 ? old_start - 1 : old_start) + "," +
               std::to_string(old_count) + " +" +
               std::to_string(new_count == 0 ? new_start - 1 : new_start) + "," +
               std::to_string(new_count) + " @@\n" + body;
        delta += static_cast<std::ptrdiff_t>(new_count) - static_cast<std::ptrdiff_t>(old_count);
        i = j + 1;
    }
    return changed ? out : std::string();
}

std::size_t syntax_error_count(const analysis::parse::Language& language, std::string_view text) {
    auto tree = analysis::parse::parse({language.ts_language(), text, nullptr, {}}, {});
    if (!tree) {
        throw core::BudgetExceeded("edit::syntax_error_count",
                                   "the text takes more processor time to parse than a file may",
                                   "leave the file out: nothing was written to it");
    }
    return syntax_error_count(language, tree.value().get());
}

std::size_t syntax_error_count(const analysis::parse::Language& language, const TSTree* tree) {
    // `block` is there without a child where the lines of a suite are not indented, or are missing.
    const bool suites = language.id() == "python";
    const auto empty = [&](TSNode node) {
        return suites && ts_node_child_count(node) == 0 &&
               std::string_view(ts_node_type(node)) == "block";
    };
    std::size_t errors = 0;
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree));
    for (;;) {
        const TSNode node = cursor.node();
        if (ts_node_is_error(node) || ts_node_is_missing(node) || empty(node)) {
            ++errors;
        }
        if ((suites || ts_node_has_error(node)) && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return errors;
            }
        }
    }
}

void atomic_write(const fs::path& path, std::string_view text) {
    detail::StagedWrite(path, text).publish();
}

namespace {

using Staged = std::vector<std::unique_ptr<detail::StagedWrite>>;

/// Whether the file reads as `text`; one that cannot be read does not.
bool holds(const fs::path& path, std::string_view text) {
    try {
        return workspace::read_text_if_exists(path) == text;
    } catch (const core::Error&) {
        return false;
    }
}

ReplaceOutcome::Problem drifted(const fs::path& path, std::size_t file) {
    return {file, core::path_to_utf8(path) + " changed on disk since it was read",
            "run the same edit again", true};
}

/// Replaces them in order. What stopped it, if one cannot be: those before it are done.
std::optional<ReplaceOutcome::Problem> publish(std::span<const Replacement> files,
                                               const Staged& staged, const ReplaceFault& fault) {
    for (std::size_t i = 0; i < files.size(); ++i) {
        try {
            if (!staged[i]->publish_over(files[i].before, files[i].after, fault)) {
                return drifted(files[i].path, i);
            }
        } catch (const core::Error& e) {
            return ReplaceOutcome::Problem{i, e.problem(), e.fix()};
        }
    }
    return std::nullopt;
}

/// Undoes every replacement before `stopped`, the last one first. What cannot go back is
/// returned, by file.
std::vector<ReplaceOutcome::Problem> take_back(std::span<const Replacement> files,
                                               const Staged& staged,
                                               const ReplaceOutcome::Problem& stopped,
                                               const ReplaceFault& fault) {
    std::vector<ReplaceOutcome::Problem> left;
    const Replacement& last = files[stopped.file];
    // The new text is in place, or may be what somebody made the text there from, or nothing is,
    // and what it took the place of could not go back. One that was to hold what it held is as it
    // was where it has that.
    const bool in_doubt = staged[stopped.file]->in_doubt() && !holds(last.path, last.before);
    if (!stopped.drifted && (staged[stopped.file]->retained() || in_doubt ||
                             (last.before != last.after && holds(last.path, last.after)))) {
        left.push_back(stopped);
    }
    for (std::size_t i = stopped.file; i-- > 0;) {
        try {
            if (!staged[i]->take_back(files[i].before, files[i].after, fault)) {
                left.push_back(
                    {i, core::path_to_utf8(files[i].path) + " was saved since it was written",
                     "read what is in it now", true});
            }
        } catch (const core::Error& e) {
            left.push_back({i, e.problem(), e.fix()});
        }
    }
    std::ranges::reverse(left);
    return left;
}

ReplaceOutcome replace(std::span<const Replacement> files, const ReplaceFault& fault,
                       const fs::path& root, const std::function<bool()>& place) {
    ReplaceOutcome out;
    Staged staged(files.size()); // null: blocked
    // core::Error below, not IoError: a read that fails throws its base (Result).
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto path = core::path_to_utf8(files[i].path.lexically_relative(root));
        if (!root.empty() && !repository_of(root, path).empty()) { // it can be indexed all the same
            out.blocked.push_back(
                {i, path + " is version control's own, and is not written", "edit it by hand"});
            continue;
        }
        try {
            const auto& file = files[i];
            detail::require_writable(file.path);
            const auto tag =
                detail::staging_tag(detail::Staged::written, file.before, file.after, file.path);
            staged[i] = std::make_unique<detail::StagedWrite>(file.path, file.after, tag, root,
                                                              static_cast<bool>(place));
        } catch (const core::Error& e) {
            out.blocked.push_back({i, e.problem(), e.fix()});
        }
    }
    // Last, so that a save made while the others were staged is seen.
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (!staged[i]) {
            continue;
        }
        try {
            if (workspace::read_text_if_exists(files[i].path) != files[i].before) {
                out.blocked.push_back(drifted(files[i].path, i));
            }
        } catch (const core::Error& e) {
            out.blocked.push_back({i, e.problem(), e.fix()});
        }
    }
    if (!out.blocked.empty() || (place && !place())) {
        return out;
    }
    auto stopped = publish(files, staged, fault);
    if (!stopped) {
        out.written = files.size();
        for (std::size_t i = 0; i < files.size(); ++i) {
            try {
                staged[i]->finish(files[i].before);
            } catch (const core::Error& e) {
                out.left.push_back({i, e.problem(), e.fix()});
            }
        }
        if (!out.left.empty()) {
            out.failed = out.left.front();
        }
        return out;
    }
    out.left = take_back(files, staged, *stopped, fault);
    out.written = out.left.size();
    if (out.left.empty()) {
        out.blocked.push_back(std::move(*stopped));
    } else {
        out.failed = std::move(stopped);
    }
    return out;
}

} // namespace

ReplaceOutcome replace_files(std::span<const Replacement> files, const ReplaceFault& fault,
                             const fs::path& root) {
    return replace(files, fault, root, {});
}

ReplaceOutcome detail::replace_for_move(std::span<const Replacement> files,
                                        const ReplaceFault& fault, const fs::path& root,
                                        const std::function<bool()>& place) {
    return replace(files, fault, root, place);
}

#if defined(_WIN32)
namespace detail {

std::optional<BY_HANDLE_FILE_INFORMATION> information(const fs::path& path) {
    const auto file = opened(path, FILE_READ_ATTRIBUTES);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !::GetFileInformationByHandle(file.get(), &info)) {
        return std::nullopt;
    }
    return info;
}

std::optional<std::string> file_security(const fs::path& path) {
    const auto file = opened(path, READ_CONTROL);
    constexpr DWORD wanted =
        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    DWORD size = 0;
    if (!file || ::GetKernelObjectSecurity(file.get(), wanted, nullptr, 0, &size) ||
        ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || size > 65536) {
        return std::nullopt;
    }
    std::string bytes(size, '\0');
    if (!::GetKernelObjectSecurity(file.get(), wanted, bytes.data(), size, &size)) {
        return std::nullopt;
    }
    return bytes;
}

bool StagedFile::preserved(const fs::path& path) const {
    const auto file = opened(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
    return file && replaceable(path) && file_security(path) == access_;
}

bool StagedFile::matches(const fs::path& path) const {
    const auto file = opened(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
    return file && original_ && file_id(path) == original_ && preserved(path);
}

Swap StagedFile::exchange_strict() {
    // ReplaceFile can merge late streams or security into the replacement.
    if (const auto error = move_new(target_, free_)) {
        cannot("replace", target_, error.value(), replace_fix);
    }
    if (const auto error = move_new(held_, target_)) {
        if (move_new(free_, target_)) {
            std::swap(held_, free_);
            keep();
            cannot("restore", target_, error.value(),
                   "the displaced file is in " + core::path_to_utf8(held_));
        }
        cannot("replace", target_, error.value(), replace_fix);
    }
    std::swap(held_, free_);
    return Swap::done;
}

} // namespace detail
#endif

} // namespace ulsp::edit
