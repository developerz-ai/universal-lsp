// Where a workspace writes the path of a file that moves, and no import does: what a test mocks, a
// build file lists, a page links to.
#include "edit/move_leads.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <optional>
#include <set>

namespace ulsp::edit::detail {
namespace {

/// What a path or a module is written with, whatever the file.
bool path_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
           u >= 0x80U || std::string_view("_-./@#~+").find(c) != std::string_view::npos;
}

bool word_char(char c) {
    return path_char(c) && std::string_view("./@#~+").find(c) == std::string_view::npos;
}

std::string_view without_ending(std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0
               ? path
               : path.substr(0, path.size() - name.size() + dot);
}

/// One thing that moves, by the names it has.
struct Subject {
    std::string path;   // where it is now
    std::string bare;   // without its ending; `src/till` of `src/till/index.ts` too
    std::string word;   // what every mention of it has
    std::string module; // Python's `app.till`; empty: it has none
};

Subject subject_of(const std::string& path) {
    Subject out{path, std::string(without_ending(path)), {}, {}};
    if (const auto stem = name_of(out.bare); stem == "index" || stem == "__init__") {
        out.bare = directory_of(out.bare);
    }
    out.word = name_of(out.bare);
    if (path.ends_with(".py") && out.bare.find('/') != std::string::npos) {
        out.module = out.bare.starts_with("src/") ? out.bare.substr(4) : out.bare;
        std::ranges::replace(out.module, '/', '.');
        out.module = out.module.find('.') == std::string::npos ? "" : out.module;
    }
    return out;
}

bool quoted(std::string_view text, std::size_t at) {
    return at != 0 && std::string_view("\"'`").find(text[at - 1]) != std::string_view::npos;
}

/// Whether `token` of the file at `path` is a way to say `subject`.
bool says(std::string_view token, std::string_view path, const Subject& subject) {
    // `importlib.import_module(".till", __package__)`
    if (token.starts_with('.') && token.find('/') == std::string_view::npos &&
        path.ends_with(".py") && subject.path.ends_with(".py")) {
        return python_path(path, token) == subject.bare;
    }
    if (!subject.module.empty() && token.starts_with(subject.module) &&
        (token.size() == subject.module.size() || token[subject.module.size()] == '.')) {
        return true;
    }
    const bool whole = name_of(token) == name_of(subject.path); // with its ending
    if (!whole && token.find('/') == std::string_view::npos) {
        return false;
    }
    const auto is = [&](const std::optional<std::string>& said) {
        return said && !said->empty() &&
               (*said == subject.path || *said == subject.bare ||
                said->starts_with(subject.path + "/"));
    };
    return is(joined({}, token)) || is(joined(directory_of(path), token)) ||
           // `${ROOT}/till.cpp` of a build file above it
           (whole && token.starts_with('/') && subject.path.ends_with(token) &&
            (directory_of(path).empty() ||
             subject.path.starts_with(std::string(directory_of(path)) + "/")));
}

class Search {
public:
    Search(const Layouts& layouts, std::vector<Subject> subjects, std::size_t limit, MovePlan& plan)
        : layouts_(layouts), subjects_(std::move(subjects)), limit_(limit), plan_(plan) {}

    /// `facts`: null for a config document.
    void read(std::string_view path, std::string_view text,
              const analysis::extract::FileFacts* facts) {
        std::set<std::size_t> told; // lines, each once
        if (facts != nullptr && import_style(facts->language) == ImportStyle::script) {
            read_templates(path, text, told);
        }
        for (const auto& subject : subjects_) {
            for (auto at = text.find(subject.word); at != std::string_view::npos;
                 at = text.find(subject.word, at + 1)) {
                auto begin = at;
                auto end = at + subject.word.size();
                if ((begin != 0 && word_char(text[begin - 1])) ||
                    (end < text.size() && word_char(text[end]))) {
                    continue;
                }
                while (begin != 0 && path_char(text[begin - 1])) {
                    --begin;
                }
                while (end < text.size() && path_char(text[end])) {
                    ++end;
                }
                auto token = text.substr(begin, end - begin);
                while (token.ends_with('.')) { // the end of a sentence
                    token.remove_suffix(1);
                }
                const auto line = text.rfind('\n', begin) + 1; // npos + 1 is 0
                // "to store it" is not the directory `store`.
                const bool plain =
                    token == subject.path && token.find_first_of("./") == std::string_view::npos;
                if (told.contains(line) || (plain && !quoted(text, begin)) ||
                    (facts != nullptr && known(*facts, token, begin, text, subject)) ||
                    !(says(token, path, subject) ||
                      (facts != nullptr && imports(token, path, *facts, subject)))) {
                    continue;
                }
                told.insert(line);
                tell(path, text, line);
            }
        }
    }

private:
    /// `./locales/${name}.js`: one of the files that it may mean moves.
    void read_templates(std::string_view path, std::string_view text, std::set<std::size_t>& told) {
        for (auto at = text.find("/${"); at != std::string_view::npos;
             at = text.find("/${", at + 1)) {
            auto begin = at;
            while (begin != 0 && path_char(text[begin - 1])) {
                --begin;
            }
            const auto close = text.find('}', at);
            const auto end = text.find_first_of("`\n", at);
            if (!text.substr(0, begin).ends_with('`') || end == std::string_view::npos ||
                text[end] != '`' || close > end) {
                continue;
            }
            const auto directory = joined(directory_of(path), text.substr(begin, at - begin));
            const auto behind = text.substr(close + 1, end - close - 1);
            const auto line = text.rfind('\n', begin) + 1; // npos + 1 is 0
            const bool may_be = std::ranges::any_of(subjects_, [&](const Subject& subject) {
                return directory == directory_of(subject.path) && subject.path.ends_with(behind);
            });
            if (may_be && told.insert(line).second) {
                tell(path, text, line);
            }
        }
    }

    /// An import, which the plan has judged, or code. `app.till.open()` of Python too, but for a
    /// file that says `import app` alone: it has the module by what the package imports.
    static bool known(const analysis::extract::FileFacts& facts, std::string_view token,
                      std::size_t at, std::string_view text, const Subject& subject) {
        if (import_style(facts.language) == ImportStyle::none) {
            return false;
        }
        if (facts.language == "python" && !quoted(text, at)) {
            return subject.module.empty() || !token.starts_with(subject.module) ||
                   std::ranges::any_of(facts.imports.spec, [&](const auto& ref) {
                       return facts.str(ref).starts_with(subject.module);
                   });
        }
        return std::ranges::any_of(facts.imports.range, [&](const auto& range) {
            return range.bytes.begin <= at && at < range.bytes.end;
        });
    }

    /// `vi.mock("@app/till")`: what an import of it would lead to.
    bool imports(std::string_view token, std::string_view path,
                 const analysis::extract::FileFacts& facts, const Subject& subject) const {
        if (import_style(facts.language) != ImportStyle::script) {
            return false;
        }
        const auto files = layouts_.before.named({.language = import_language(facts.language),
                                                  .importer = path,
                                                  .spec = token,
                                                  .taken = {},
                                                  .facts = &facts});
        return std::ranges::find(files, subject.path) != files.end();
    }

    void tell(std::string_view path, std::string_view text, std::size_t line) {
        if (plan_.mentions.size() == limit_) {
            ++plan_.more_mentions;
        } else {
            plan_.mentions.push_back(mention_at(path, text, line));
        }
    }

    const Layouts& layouts_;
    std::vector<Subject> subjects_;
    std::size_t limit_;
    MovePlan& plan_;
};

/// The symbolic links of the workspace that lead to what moves, and the directories of a write that
/// was stopped. git keeps such a link as it is, and the index has neither, so the disk is asked.
/// False: the time was up.
bool find_links(const std::filesystem::path& root, const std::vector<PathMove>& moves,
                const std::function<bool()>& expired, MovePlan& plan) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator each(root, options, ec), end; !ec && each != end;
         each.increment(ec)) {
        std::error_code ignored;
        const auto kind = each->symlink_status(ignored).type();
        if (kind == fs::file_type::directory) {
            const auto name = core::path_to_utf8(each->path().filename());
            if (name == ".git" || name == "node_modules") {
                each.disable_recursion_pending(); // whoever fills those makes the link again
            } else if (is_staging(each->path().filename())) {
                each.disable_recursion_pending();
                plan.stagings.push_back(core::path_to_utf8(each->path().lexically_relative(root)));
            }
            if (expired && expired()) {
                return false;
            }
        }
        if (kind != fs::file_type::symlink) {
            continue;
        }
        const auto target = fs::read_symlink(each->path(), ignored);
        const auto leads =
            target.is_absolute()
                ? target.lexically_relative(root)
                : (each->path().parent_path() / target).lexically_relative(root).lexically_normal();
        const auto path = core::path_to_utf8(leads);
        if (!ignored && path_after(moves, path) != path) {
            plan.mentions.push_back({core::path_to_utf8(each->path().lexically_relative(root)), 0,
                                     "a symbolic link to " + core::path_to_utf8(target)});
        }
    }
    return true;
}

} // namespace

void find_mentions(
    const indexer::IndexSnapshot& snap, const std::filesystem::path& root, const Layouts& layouts,
    const MoveRequest& request,
    const std::function<const analysis::extract::FileFacts&(std::uint32_t file)>& facts,
    const std::function<bool()>& expired, MovePlan& plan) {
    std::vector<Subject> subjects;
    for (const auto& move : request.moves) {
        const bool file = snap.file_index(move.from).has_value();
        subjects.push_back(
            file ? subject_of(move.from)
                 : Subject{move.from, move.from, std::string(name_of(move.from)), {}});
        if (file && move.from.ends_with(".scss") && name_of(move.from).starts_with('_')) {
            auto partial = subjects.back(); // which is said without its `_`
            partial.word.erase(0, 1);
            partial.bare.erase(partial.bare.size() - name_of(partial.bare).size(), 1);
            subjects.push_back(std::move(partial));
        }
    }
    Search search(layouts, std::move(subjects), request.mentions, plan);
    const auto files = snap.files();
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        if (expired && expired()) {
            plan.unsearched += files.size() - f;
            plan.links_unread = true;
            return;
        }
        const auto& file = *files[f];
        if (file.is_config()) {
            search.read(file.path, file.config, nullptr);
            continue;
        }
        try {
            if (const auto text =
                    workspace::read_text_beneath(root, core::path_from_utf8(file.path))) {
                search.read(file.path, *text, &facts(f));
            }
        } catch (const core::Error&) { // it cannot be read, which is told as one not searched
            ++plan.unsearched;
        }
    }
    plan.links_unread = !find_links(root, request.moves, expired, plan);
}

} // namespace ulsp::edit::detail
