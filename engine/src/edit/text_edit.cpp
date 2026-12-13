#include "engine/edit/text_edit.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <fstream>
#include <memory>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#endif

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

/// The temporary file of one replacement, removed on destruction (RAII).
#if defined(_WIN32)
/// A name in an owner-only directory beside the file.
class TempFile {
public:
    TempFile(const fs::path& path, bool /*replaces*/)
        : dir_(fs::absolute(path).parent_path(), ".ulsp-tmp-"), path_(dir_.path() / "new") {}

    const fs::path& path() const noexcept { return path_; }

private:
    core::PrivateDir dir_;
    fs::path path_;
};
#else
/// Created here, never adopted, and owner-only when it replaces a file: that
/// file's access rules are copied once the text is complete. Not a PrivateDir,
/// which refuses a directory that a shared group may write: one a team edits.
class TempFile {
public:
    TempFile(const fs::path& path, bool replaces)
        : path_(path.string() + ".ulsp-tmp-" + std::to_string(::getpid())) {
        const core::UniqueFd created(
            ::open(path_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, replaces ? 0600 : 0666));
        if (!created.valid()) {
            const int error = errno;
            throw core::IoError(
                "edit::atomic_write",
                "cannot create " + path_.string() + ": " + std::system_category().message(error),
                error == EEXIST ? "remove it if no other edit of this file is running"
                                : "check the directory is writable and the disk has space");
        }
    }

    ~TempFile() {
        std::error_code ignored; // absent once renamed
        fs::remove(path_, ignored);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    TempFile(TempFile&&) = delete;
    TempFile& operator=(TempFile&&) = delete;

    const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};
#endif

/// A replacement complete beside its file, access rules included: everything
/// that can be refused has been, and `publish` is one rename.
class StagedWrite {
public:
    StagedWrite(const fs::path& path, std::string_view text) : path_(path) {
        std::error_code ec;
        // The file whose access rules the new one takes: a symlink's target.
        const fs::path original = fs::canonical(path, ec);
        const bool replaces = !ec;
        if (ec && ec != std::errc::no_such_file_or_directory) {
            throw core::IoError("edit::atomic_write",
                                "cannot inspect " + path.string() + ": " + ec.message(),
                                "check the file and its directory are accessible");
        }
        temp_ = std::make_unique<TempFile>(path, replaces);
        if (replaces) {
            core::drop_inherited_access(temp_->path());
        }
        std::ofstream out(temp_->path(), std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            throw core::IoError("edit::atomic_write", "cannot write " + temp_->path().string(),
                                "check the directory is writable and the disk has space");
        }
        if (replaces) {
            core::copy_file_access(temp_->path(), original);
        }
    }

    void publish() const {
        std::error_code ec;
        fs::rename(temp_->path(), path_, ec);
        if (ec) {
            throw core::IoError("edit::atomic_write",
                                "cannot replace " + path_.string() + ": " + ec.message(),
                                "check the file is writable");
        }
    }

private:
    fs::path path_;
    std::unique_ptr<TempFile> temp_;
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
        throw core::InvariantError("edit::syntax_error_count",
                                   std::string("parsing failed: ") + tree.error().what(),
                                   "report it: a parse with no stop token cannot fail");
    }
    std::size_t errors = 0;
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree.value().get()));
    for (;;) {
        const TSNode node = cursor.node();
        if (ts_node_is_error(node) || ts_node_is_missing(node)) {
            ++errors;
        }
        if (ts_node_has_error(node) && ts_tree_cursor_goto_first_child(cursor.get())) {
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
    StagedWrite(path, text).publish();
}

ReplaceOutcome replace_files(std::span<const Replacement> files, const ReplaceFault& fault) {
    ReplaceOutcome out;
    std::vector<StagedWrite> staged;
    staged.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        try {
            staged.emplace_back(files[i].path, files[i].after);
        } catch (const core::IoError& e) {
            out.blocked.push_back({i, e.problem(), e.fix()});
        }
    }
    // Last, so that a save made while the others were staged is seen.
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (std::any_of(out.blocked.begin(), out.blocked.end(),
                        [i](const auto& b) { return b.file == i; })) {
            continue; // already named
        }
        const auto& path = files[i].path;
        try {
            if (workspace::read_text_if_exists(path) != files[i].before) {
                out.blocked.push_back({i, path.string() + " changed on disk since it was read",
                                       "run the same edit again", true});
            }
        } catch (const core::IoError& e) {
            out.blocked.push_back({i, e.problem(), e.fix()});
        }
    }
    if (!out.blocked.empty()) {
        return out;
    }
    for (; out.written < files.size(); ++out.written) {
        try {
            if (fault) {
                fault(files[out.written].path);
            }
            staged[out.written].publish();
        } catch (const core::IoError& e) {
            out.failed = {out.written, e.problem(), e.fix()};
            break;
        }
    }
    return out;
}

} // namespace ulsp::edit
