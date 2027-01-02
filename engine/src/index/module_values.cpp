// Whether a module is a value somewhere: `{ ...till }`, `run(till)`, `export { till }`. By its own
// name its members are read as `till.open`; from then on `api.open` may be one of them.
#include "index/file_text.hpp"
#include "index/name_syntax.hpp"
#include "index/named_files.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;

namespace {

/// The names that a file, whose text says `facts`, binds to all of file `file`.
std::vector<std::string_view> bound_whole(const IndexSnapshot& snap, std::uint32_t importer,
                                          const analysis::extract::FileFacts& facts,
                                          std::uint32_t file, const std::filesystem::path& root) {
    const auto& imports = facts.imports;
    NamedFiles named(snap, importer, root);
    std::vector<std::string_view> out;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto item = at < imports.exported_names.size()
                                  ? facts.str(imports.exported_names[at])
                                  : std::string_view{};
            // `from app import till` may take a file by its name, and CommonJS a module as the
            // default of what it exports.
            const bool member =
                !item.empty() && item != analysis::extract::kWholeModule && item != "default";
            if (member && snap.files()[importer]->language() != "python") {
                continue;
            }
            const std::vector<std::string_view> members(member ? 1 : 0, item);
            const auto files = named.of(facts.str(imports.spec[i]), members);
            if (std::ranges::find(files, file) != files.end() &&
                (!member || spec_names(item, snap.files()[file]->path))) {
                out.push_back(facts.str(imports.bound_names[at]));
            }
        }
    }
    return out;
}

constexpr std::string_view kBlanks = " \t\r\n";

/// What of the code stands before `at`: no blanks, and no comment of a line above, whose text may
/// end in a `.` like what a member is read of.
std::string_view code_before(std::string_view text, std::size_t at, std::string_view comment) {
    auto before = text.substr(0, at);
    for (;;) {
        const auto last = before.find_last_not_of(kBlanks) + 1; // npos + 1 is 0
        const bool above = before.find('\n', last) != std::string_view::npos;
        before = before.substr(0, last);
        const auto remark =
            above ? before.find(comment, before.rfind('\n') + 1) : std::string_view::npos;
        if (remark == std::string_view::npos) {
            return before;
        }
        before = before.substr(0, remark);
    }
}

/// Whether what stands behind `before` in Python, with a `:` after it, is a key of a dictionary: in
/// braces, or in a list that is no function's. True where that list begins too far above to tell.
bool is_a_key(std::string_view before) {
    constexpr std::size_t most = 1024;
    if (before.ends_with('{')) {
        return true;
    }
    if (!before.ends_with(',')) {
        return false; // `if till:`, `def go(till: int)`
    }
    int closed = 0;
    for (auto at = before.size(); at > 0 && before.size() - at < most; --at) {
        const char c = before[at - 1];
        closed += c == ')' || c == ']' || c == '}' ? 1 : 0;
        if ((c == '(' || c == '[' || c == '{') && closed-- == 0) {
            const auto word = before.substr(0, at - 1).find_last_of(kBlanks) + 1;
            return c != '(' || !before.substr(0, word).ends_with("def ");
        }
    }
    return true;
}

} // namespace

bool has_value(std::string_view text, std::string_view name,
               const std::vector<analysis::extract::Range>& statements, std::string_view language) {
    const bool python = language == "python";
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const auto end = at + name.size();
        if (!whole_word(text, at, end) ||
            std::ranges::any_of(statements, [&](const analysis::extract::Range& range) {
                return range.bytes.begin <= at && at < range.bytes.end;
            })) {
            continue;
        }
        // The line below is another statement of Python, and where it is none that is asked about.
        const auto next = text.find_first_not_of(python ? " \t" : kBlanks, end);
        const auto after = text.substr(std::min(next, text.size()));
        const auto before = code_before(text, at, python ? "#" : "//");
        // `ready ? till : other`, and no key of an object, parameter or `if till:`.
        const bool picked = before.ends_with('?') || before.ends_with("||") ||
                            before.ends_with("&&") ||
                            (python && after.starts_with(':') && is_a_key(before));
        const bool read = after.starts_with('.') || after.starts_with('[') ||
                          after.starts_with("?.") || (after.starts_with(':') && !picked) ||
                          (after.starts_with('=') && !after.starts_with("=="));
        const bool member = before.ends_with('.') && !before.ends_with("...");
        if (!read && !member) {
            return true;
        }
    }
    return false;
}

bool WorkspaceWords::handed_on_by(std::uint32_t importer, const analysis::extract::FileFacts& facts,
                                  std::string_view text, std::uint32_t file) const {
    return std::ranges::any_of(
        bound_whole(snap_, importer, facts, file, root_), [&](std::string_view name) {
            return has_value(text, name, facts.imports.range, facts.language);
        });
}

bool WorkspaceWords::hands_on(std::uint32_t file) {
    {
        const std::scoped_lock lock(handed_mutex_);
        if (const auto known = handed_on_.find(file); known != handed_on_.end()) {
            return known->second;
        }
    }
    const auto& g = snap_.graph();
    const auto handed_on_as_indexed = [&](std::uint32_t importer) {
        const auto& record = *snap_.files()[importer];
        const auto& facts = record.extracted->surface();
        if (bound_whole(snap_, importer, facts, file, root_).empty()) {
            return false; // and the file need not be read
        }
        const NameScan disk{.root = root_};
        const FileText held(disk, record.path);
        return handed_on_by(importer, facts, held.view(), file);
    };
    const bool handed = std::ranges::any_of(g.in(snap_.file_node(file)), [&](const QueryEdge& e) {
        const auto& from = g.ref(e.node);
        return analysis::graph::certain_of(e.kind) == EdgeKind::imports && from.row == kNoIndex &&
               !snap_.files()[from.file]->is_config() && handed_on_as_indexed(from.file);
    });
    const std::scoped_lock lock(handed_mutex_);
    return handed_on_.emplace(file, handed).first->second;
}

} // namespace ulsp::indexer
