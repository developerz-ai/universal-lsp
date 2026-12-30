// Where a workspace writes the path of a file that moves, and no import does: what a test mocks, a
// build file lists, a page links to.
#include "edit/move_spelling.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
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

/// Whether `token` of the file at `path` is a way to say `subject`.
bool says(std::string_view token, std::string_view path, const Subject& subject) {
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
                if (told.contains(line) || (facts != nullptr && known(*facts, begin, text)) ||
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
    /// An import, which the plan has judged, or code: `app.till.open()` of Python.
    static bool known(const analysis::extract::FileFacts& facts, std::size_t at,
                      std::string_view text) {
        if (import_style(facts.language) == ImportStyle::none) {
            return false;
        }
        const char before = at == 0 ? '\0' : text[at - 1];
        const bool quoted = before == '"' || before == '\'' || before == '`';
        return (facts.language == "python" && !quoted) ||
               std::ranges::any_of(facts.imports.range, [&](const auto& range) {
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
            return;
        }
        constexpr std::size_t longest = 160;
        auto code = core::one_line(std::string(text.substr(line, text.find('\n', line) - line)));
        code.erase(0, std::min(code.find_first_not_of(" \t"), code.size()));
        plan_.mentions.push_back(
            {std::string(path),
             static_cast<std::uint32_t>(
                 1 +
                 std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(line), '\n')),
             std::string(core::utf8::head(code, longest))});
    }

    const Layouts& layouts_;
    std::vector<Subject> subjects_;
    std::size_t limit_;
    MovePlan& plan_;
};

} // namespace

void find_mentions(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                   const Layouts& layouts, const MoveRequest& request,
                   const std::function<bool()>& expired, MovePlan& plan) {
    std::vector<Subject> subjects;
    for (const auto& move : request.moves) {
        const bool file = snap.file_index(move.from).has_value();
        subjects.push_back(
            file ? subject_of(move.from)
                 : Subject{move.from, move.from, std::string(name_of(move.from)), {}});
    }
    Search search(layouts, std::move(subjects), request.mentions, plan);
    const auto files = snap.files();
    for (std::size_t f = 0; f < files.size(); ++f) {
        if (expired && expired()) {
            plan.unsearched += files.size() - f;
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
                search.read(file.path, *text, &file.extracted->surface());
            }
        } catch (const core::Error&) { // it cannot be read, which is told as one not searched
            ++plan.unsearched;
        }
    }
}

} // namespace ulsp::edit::detail
