// Where a workspace writes the path of a file that moves, and no import does: what a test mocks, a
// build file lists, a page links to.
#include "edit/made_paths.hpp"
#include "edit/move_leads.hpp"
#include "edit/python_names.hpp"
#include "edit/text_places.hpp"
#include "engine/core/path_encoding.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>

namespace ulsp::edit::detail {
namespace {

std::string_view without_ending(std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0
               ? path
               : path.substr(0, path.size() - name.size() + dot);
}

/// `path` below the directory that its language reads a module's name from, as far as its own
/// says: `app/till` for `src/app/till`, and in Lua for `lua/app/till` and `kit.nvim/lua/app/till`.
std::string_view module_below(std::string_view path, bool lua) {
    if (lua) {
        const auto at = ("/" + std::string(path)).rfind("/lua/");
        if (at != std::string::npos) {
            return path.substr(at + 4);
        }
    }
    return path.starts_with("src/") ? path.substr(4) : path;
}

std::string dotted(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '/', '.');
    return out;
}

/// One thing that moves, by the names it has.
struct Subject {
    enum class Module : std::uint8_t { none, python, lua };

    bool file = true; // else a directory
    std::string path; // where it is now
    std::string bare; // without its ending; `src/till` of `src/till/index.ts` too
    std::string word; // what every mention of it has
    Module of = Module::none;
    /// `app.till`; one word for a directory alone: "till" is any word, and "app.till" of app/ is
    /// not.
    std::string module;
};

Subject subject_of(const std::string& path, bool file, Subject::Module of) {
    Subject out{file, path, std::string(file ? without_ending(path) : path), {}, of, {}};
    const auto stem = name_of(out.bare);
    if (file &&
        (stem == "index" || stem == "__init__" || (stem == "init" && of == Subject::Module::lua))) {
        out.bare = out.bare.substr(0, out.bare.rfind('/')); // of the root: as it is
    }
    out.word = name_of(out.bare);
    if (of != Subject::Module::none) {
        out.module = dotted(module_below(out.bare, of == Subject::Module::lua));
        if (file && out.module.find('.') == std::string::npos) {
            out.module.clear();
        }
    }
    return out;
}

bool is_quote(char c) {
    return c == '"' || c == '\'' || c == '`';
}

bool quoted(std::string_view text, std::size_t at) {
    return at != 0 && is_quote(text[at - 1]);
}

/// `name` is `module`, or something in it.
bool is_of(std::string_view name, std::string_view module) {
    return !module.empty() && name.starts_with(module) &&
           (name.size() == module.size() || name[module.size()] == '.');
}

/// The string that is given behind the one that ends where `behind` begins: `app` of
/// `import_module(".till", "app")`. Empty: something else is, or nothing.
std::string_view given_next(std::string_view behind) {
    if (behind.empty() || !is_quote(behind.front())) {
        return {};
    }
    const auto skip = [&](std::string_view signs) {
        behind.remove_prefix(std::min(behind.find_first_not_of(signs), behind.size()));
    };
    behind.remove_prefix(1);
    skip(", \t\r\n");
    constexpr std::string_view named = "package=";
    behind.remove_prefix(behind.starts_with(named) ? named.size() : 0);
    if (behind.empty() || !is_quote(behind.front())) {
        return {};
    }
    const auto end = behind.find(behind.front(), 1);
    return end == std::string_view::npos ? std::string_view{} : behind.substr(1, end - 1);
}

/// `File.expand_path("../src/till", __FILE__)`: the string is a path from the file itself.
bool is_from_file(std::string_view behind) {
    const auto next = behind.substr(std::min(behind.find_first_not_of("\"', \t"), behind.size()));
    return next.starts_with("__FILE__");
}

class Search {
public:
    Search(const Layouts& layouts, const std::vector<WorkspaceLink>& links,
           std::vector<Subject> subjects, std::size_t limit, const std::function<bool()>& expired,
           MovePlan& plan)
        : layouts_(layouts), links_(links), subjects_(std::move(subjects)), limit_(limit),
          expired_(expired), plan_(plan) {}

    /// False: the time was up. A call has one subject or two, a file and its declarations, and each
    /// goes over the text once. `written`: what the plan writes in the file.
    bool read(const SearchedFile& file, const std::vector<TextEdit>* written) {
        const Of of(file, written);
        std::set<std::uint32_t> told; // lines, each once
        if (file.facts != nullptr && import_style(file.facts->language) != ImportStyle::none) {
            read_made(file, told);
        }
        return std::ranges::all_of(
            subjects_, [&](const Subject& subject) { return read_for(subject, file, of, told); });
    }

private:
    /// What is asked of a file at many places.
    struct Of {
        Of(const SearchedFile& file, const std::vector<TextEdit>* edits)
            : path(file.path), facts(file.facts), written(edits) {}

        /// An import stands there, or what the plan writes anew.
        bool followed(std::size_t at) const {
            if (written != nullptr) { // in their order
                const auto next = std::ranges::upper_bound(*written, at, {}, &TextEdit::begin);
                if (next != written->begin() && at < std::prev(next)->end) {
                    return true;
                }
            }
            if (!ranges) {
                ranges.emplace(*facts);
            }
            return ranges->hold(at);
        }

        const PythonNames& names() const {
            if (!python) {
                python.emplace(*facts, path);
            }
            return *python;
        }

        std::string_view path;
        const analysis::extract::FileFacts* facts;
        const std::vector<TextEdit>* written;
        mutable std::optional<ImportRanges> ranges; // most files have no place to ask for
        mutable std::optional<PythonNames> python;
    };

    bool read_for(const Subject& subject, const SearchedFile& file, const Of& of,
                  std::set<std::uint32_t>& told) {
        const auto text = file.text;
        LineAt line(text);
        auto next = text.find(subject.word);
        while (next != std::string_view::npos) {
            auto begin = next;
            auto end = next + subject.word.size();
            if ((begin != 0 && word_char(text[begin - 1])) ||
                (end < text.size() && word_char(text[end]))) {
                next = text.find(subject.word, next + 1);
                continue;
            }
            if (expired_ && expired_()) { // the resolver may be asked for each
                return false;
            }
            while (begin != 0 && path_char(text[begin - 1])) {
                --begin;
            }
            while (end < text.size() && path_char(text[end])) {
                ++end;
            }
            line.go(begin);
            if (!told.contains(line.number()) && names(subject, text, begin, end, of)) {
                told.insert(line.number());
                tell(file.path, line, text);
            }
            // The rest of the token says what it says, and a line is told once.
            next = told.contains(line.number()) ? line.end() : std::max(end, next + 1);
            next = next == std::string_view::npos ? next : text.find(subject.word, next);
        }
        return true;
    }

    /// Whether what stands from `begin` to `end` names `subject`, and no import or edit does.
    bool names(const Subject& subject, std::string_view text, std::size_t begin, std::size_t end,
               const Of& of) const {
        const auto* facts = of.facts;
        const auto style = facts == nullptr ? ImportStyle::none : import_style(facts->language);
        if (style == ImportStyle::script && begin != 0 && text[begin - 1] == '$') {
            --begin; // `$lib/till`
        }
        auto token = text.substr(begin, end - begin);
        while (token.ends_with('.')) { // the end of a sentence
            token.remove_suffix(1);
        }
        if (style != ImportStyle::script && begin != 0 && text[begin - 1] == '$') {
            token.remove_prefix(std::min(token.find('/'), token.size())); // `"$root/src/till.php"`
        }
        const bool in_quotes = quoted(text, begin);
        // "to store it" is not the directory `store`.
        if (token == subject.path && token.find_first_of("./") == std::string_view::npos &&
            !in_quotes) {
            return false;
        }
        if (token.empty() || (style != ImportStyle::none && of.followed(begin))) {
            return false;
        }
        if (style == ImportStyle::python && !in_quotes) {
            return subject.of == Subject::Module::python &&
                   (of.names().say(token, subject.bare) ||
                    of.names().say(token, module_below(subject.bare, false)));
        }
        return says(token, of.path, subject, in_quotes, text.substr(end)) ||
               (facts != nullptr && imports(token, of.path, *facts, subject));
    }

    /// Whether `token` of the file at `path` is a way to say `subject`; `behind` is the text that
    /// follows it.
    bool says(std::string_view token, std::string_view path, const Subject& subject, bool in_quotes,
              std::string_view behind) const {
        if (subject.of == Subject::Module::python) {
            // `importlib.import_module(".till", __package__)`
            if (token.starts_with('.') && token.find('/') == std::string_view::npos &&
                path.ends_with(".py")) {
                const auto package = given_next(behind);
                if (!package.empty()) {
                    return is_of(relative_name(token, package), subject.module);
                }
                const auto said = python_path(path, token);
                return said && is_at(*said, subject);
            }
            if (is_module(token, subject, in_quotes)) {
                return true;
            }
        } else if (subject.of == Subject::Module::lua && in_quotes &&
                   is_module(dotted(token), subject, in_quotes)) { // `package.loaded["app.till"]`
            return true;
        }
        const bool whole = name_of(token) == name_of(subject.path); // with its ending
        if (!whole && token.find('/') == std::string_view::npos) {
            return false;
        }
        const auto is = [&](const std::optional<std::string>& said) {
            return said && !said->empty() &&
                   (is_at(*said, subject) ||
                    is_at(behind_link(links_, *said).value_or(""), subject));
        };
        return is(joined({}, token)) || is(joined(directory_of(path), token)) ||
               (path.ends_with(".rb") && is_from_file(behind) && is(joined(path, token))) ||
               // `${ROOT}/till.cpp` of a build file above it
               (whole && token.starts_with('/') && subject.path.ends_with(token) &&
                (directory_of(path).empty() ||
                 subject.path.starts_with(std::string(directory_of(path)) + "/")));
    }

    /// Whether `name` is the module of `subject`, or something in it. Below a directory of one word
    /// there has to be such a module: "app.json" is a file.
    bool is_module(std::string_view name, const Subject& subject, bool in_quotes) const {
        if (!is_of(name, subject.module)) {
            return false;
        }
        if (subject.module.find('.') != std::string::npos) {
            return true;
        }
        const auto rest = name.substr(std::min(subject.module.size() + 1, name.size()));
        const auto below = subject.path + "/" + std::string(rest.substr(0, rest.find('.')));
        const auto has = [&](std::string_view ending) {
            return layouts_.before.has(below + std::string(ending));
        };
        return in_quotes && !rest.empty() &&
               (subject.of == Subject::Module::lua ? has(".lua") || has("/init.lua")
                                                   : has(".py") || has("/__init__.py"));
    }

    static bool is_at(std::string_view path, const Subject& subject) {
        return path == subject.path || path == subject.bare || path.starts_with(subject.path + "/");
    }

    /// `app.till` for `.till` of the package `app`.
    static std::string relative_name(std::string_view token, std::string_view package) {
        const auto dots = std::min(token.find_first_not_of('.'), token.size());
        for (std::size_t up = 1; up < dots; ++up) {
            package = package.substr(
                0, package.find('.') == std::string_view::npos ? 0 : package.rfind('.'));
        }
        return std::string(package) + "." + std::string(token.substr(dots));
    }

    /// `./locales/${name}.js`: one of the files that it may mean moves.
    void read_made(const SearchedFile& file, std::set<std::uint32_t>& told) {
        const auto text = file.text;
        const auto beside = directory_of(file.path);
        const bool may =
            !links_.empty() || std::ranges::any_of(subjects_, [&](const Subject& each) {
                const auto dir = directory_of(each.bare);
                return dir.empty() || beside == dir || beside.starts_with(std::string(dir) + "/") ||
                       text.find(name_of(dir)) != std::string_view::npos;
            });
        if (!may) { // most files
            return;
        }
        LineAt line(text);
        for (auto made = next_made_path(text, file.facts->language, 0); made;
             made = next_made_path(text, file.facts->language,
                                   made->begin + made->directory.size() + 1)) {
            line.go(made->begin);
            if (std::ranges::any_of(
                    subjects_, [&](const Subject& each) { return may_be(*made, file, each); }) &&
                told.insert(line.number()).second) {
                tell(file.path, line, text);
            }
        }
    }

    bool may_be(const MadePath& made, const SearchedFile& file, const Subject& subject) const {
        const auto ends_so = [&](std::string_view name) {
            return name.ends_with(made.behind) || // or a file of the directory is meant
                   (!subject.file && made.behind.starts_with(made.dotted ? '.' : '/'));
        };
        if (!made.dotted) {
            const auto is = [&](const std::optional<std::string>& said) {
                return said && std::ranges::any_of(
                                   std::array<std::string_view, 2>{subject.path, subject.bare},
                                   [&](std::string_view each) {
                                       const auto dir = directory_of(each);
                                       return ends_so(each) &&
                                              (*said == dir || behind_link(links_, *said) == dir);
                                   });
            };
            return is(joined(directory_of(file.path), made.directory)) ||
                   (!made.directory.starts_with('.') && is(joined({}, made.directory)));
        }
        const auto dir = directory_of(subject.bare);
        auto name = made.directory;
        name.remove_suffix(1); // its last `.`
        const bool lua = subject.of == Subject::Module::lua;
        if (subject.of == Subject::Module::none || lua != (file.facts->language == "lua") ||
            !ends_so(dotted(subject.bare))) {
            return false;
        }
        return name.starts_with('.')
                   ? !lua && python_path(file.path, name) == dir
                   : name == dotted(module_below(dir, lua)) || name == dotted(dir);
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

    void tell(std::string_view path, const LineAt& line, std::string_view text) {
        if (plan_.mentions.size() == limit_) {
            ++plan_.more_mentions;
        } else {
            plan_.mentions.push_back(
                {std::string(path), line.number(), shown_line(text, line.begin())});
        }
    }

    const Layouts& layouts_;
    const std::vector<WorkspaceLink>& links_;
    std::vector<Subject> subjects_;
    std::size_t limit_;
    const std::function<bool()>& expired_;
    MovePlan& plan_;
};

/// What a name with dots in it, of the file or directory at `path`, is.
Subject::Module module_of(const indexer::IndexSnapshot& snap, std::string_view path, bool file) {
    const auto by_ending = [](std::string_view each) {
        return each.ends_with(".py")    ? Subject::Module::python
               : each.ends_with(".lua") ? Subject::Module::lua
                                        : Subject::Module::none;
    };
    if (file) {
        return by_ending(path);
    }
    const auto in_it = std::string(path) + "/";
    for (const auto& each : snap.files()) {
        if (each->path.starts_with(in_it)) {
            if (const auto of = by_ending(each->path); of != Subject::Module::none) {
                return of;
            }
        }
    }
    return Subject::Module::none;
}

} // namespace

void tell_links(const std::vector<WorkspaceLink>& links, const MoveRequest& request,
                MovePlan& plan) {
    std::size_t told = 0; // beside the other mentions: that such a one breaks is certain
    for (const auto& link : links) {
        if (path_after(request.moves, link.to) == link.to) {
            continue;
        }
        if (told == request.mentions) {
            ++plan.more_mentions;
            continue;
        }
        ++told;
        plan.mentions.push_back({link.path, 0, "a symbolic link to " + link.said});
    }
}

void find_mentions(
    const indexer::IndexSnapshot& snap, const std::filesystem::path& root, const Layouts& layouts,
    const std::vector<WorkspaceLink>& links, const MoveRequest& request,
    const std::function<const analysis::extract::FileFacts&(std::uint32_t file)>& facts,
    const std::function<bool()>& expired, MovePlan& plan) {
    std::vector<Subject> subjects;
    for (const auto& move : request.moves) {
        const bool file = snap.file_index(move.from).has_value();
        subjects.push_back(subject_of(move.from, file, module_of(snap, move.from, file)));
        if (file && move.from.ends_with(".scss") && name_of(move.from).starts_with('_')) {
            auto partial = subjects.back(); // which is said without its `_`
            partial.word.erase(0, 1);
            partial.bare.erase(partial.bare.size() - name_of(partial.bare).size(), 1);
            subjects.push_back(std::move(partial));
        }
    }
    const auto shortest = std::ranges::min_element(
        subjects, {}, [](const Subject& each) { return each.word.size(); });
    if (shortest == subjects.end()) {
        return; // nothing moves
    }
    plan.mention_word = shortest->word;
    Search search(layouts, links, std::move(subjects), request.mentions, expired, plan);
    const auto files = snap.files();
    auto edited = plan.files.begin(); // by file, as those are
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        const auto& file = *files[f];
        while (edited != plan.files.end() && edited->file < f) {
            ++edited;
        }
        const auto* written =
            edited != plan.files.end() && edited->file == f ? &edited->edits : nullptr;
        bool searched = !expired || !expired();
        if (searched && file.is_config()) {
            searched = search.read({file.path, file.config, nullptr}, nullptr);
        } else if (searched) {
            try {
                const auto text =
                    workspace::read_text_beneath(root, core::path_from_utf8(file.path));
                searched = !text || search.read({file.path, *text, &facts(f)}, written);
            } catch (const core::Error&) { // it cannot be read, which is told as one not searched
                ++plan.unsearched;
            }
        }
        if (!searched) {
            plan.unsearched += files.size() - f;
            return;
        }
    }
}

} // namespace ulsp::edit::detail
