// Where a workspace writes the path of a file that moves, and no import does: what a test mocks, a
// build file lists, a page links to.
#include "edit/move_leads.hpp"
#include "edit/text_places.hpp"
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
        out.bare = out.bare.substr(0, out.bare.rfind('/')); // of the root: as it is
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
    Search(const Layouts& layouts, std::vector<Subject> subjects, std::size_t limit,
           const std::function<bool()>& expired, MovePlan& plan)
        : layouts_(layouts), subjects_(std::move(subjects)), limit_(limit), expired_(expired),
          plan_(plan) {}

    /// False: the time was up. A call has one subject or two, a file and its declarations, and each
    /// goes over the text once.
    bool read(const SearchedFile& file) {
        const Of of(file);
        std::set<std::uint32_t> told; // lines, each once
        if (file.facts != nullptr && import_style(file.facts->language) == ImportStyle::script) {
            read_templates(file, told);
        }
        return std::ranges::all_of(
            subjects_, [&](const Subject& subject) { return read_for(subject, file, of, told); });
    }

private:
    /// What is asked of a file at many places.
    struct Of {
        explicit Of(const SearchedFile& file) : facts(file.facts) {}

        const ImportRanges& imports() const {
            if (!ranges) {
                ranges.emplace(*facts);
            }
            return *ranges;
        }

        const analysis::extract::FileFacts* facts;
        mutable std::optional<ImportRanges> ranges; // most files have no place to ask for
    };

    bool read_for(const Subject& subject, const SearchedFile& file, const Of& of,
                  std::set<std::uint32_t>& told) {
        const auto text = file.text;
        const auto* facts = file.facts;
        std::optional<bool> taken; // whether an import here names Python's module
        const auto known = [&](std::string_view token, std::size_t at) {
            if (facts->language != "python" || quoted(text, at)) {
                return import_style(facts->language) != ImportStyle::none && of.imports().hold(at);
            }
            if (!taken) {
                taken = std::ranges::any_of(facts->imports.spec, [&](const auto& ref) {
                    return facts->str(ref).starts_with(subject.module);
                });
            }
            return subject.module.empty() || !token.starts_with(subject.module) || *taken;
        };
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
            auto token = text.substr(begin, end - begin);
            while (token.ends_with('.')) { // the end of a sentence
                token.remove_suffix(1);
            }
            line.go(begin);
            // "to store it" is not the directory `store`.
            const bool plain =
                token == subject.path && token.find_first_of("./") == std::string_view::npos;
            const bool here = !told.contains(line.number()) && (!plain || quoted(text, begin)) &&
                              (facts == nullptr || !known(token, begin)) &&
                              (says(token, file.path, subject) ||
                               (facts != nullptr && imports(token, file.path, *facts, subject)));
            if (here) {
                told.insert(line.number());
                tell(file.path, line, text);
            }
            // The rest of the token says what it says, and a line is told once.
            next = told.contains(line.number()) ? line.end() : std::max(end, next + 1);
            next = next == std::string_view::npos ? next : text.find(subject.word, next);
        }
        return true;
    }

    /// `./locales/${name}.js`: one of the files that it may mean moves.
    void read_templates(const SearchedFile& file, std::set<std::uint32_t>& told) {
        const auto text = file.text;
        LineAt line(text);
        for (auto at = text.find("/${"); at != std::string_view::npos;
             at = text.find("/${", at + 1)) {
            auto begin = at;
            while (begin != 0 && path_char(text[begin - 1])) {
                --begin;
            }
            if (!text.substr(0, begin).ends_with('`')) {
                continue;
            }
            const auto rest = text.substr(at, text.find_first_of("`\n", at) - at);
            const auto close = rest.find('}');
            if (at + rest.size() == text.size() || text[at + rest.size()] != '`' ||
                close == std::string_view::npos) {
                continue;
            }
            const auto directory = joined(directory_of(file.path), text.substr(begin, at - begin));
            const auto behind = rest.substr(close + 1);
            const bool may_be = std::ranges::any_of(subjects_, [&](const Subject& subject) {
                return directory == directory_of(subject.path) && subject.path.ends_with(behind);
            });
            line.go(begin);
            if (may_be && told.insert(line.number()).second) {
                tell(file.path, line, text);
            }
        }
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
    std::vector<Subject> subjects_;
    std::size_t limit_;
    const std::function<bool()>& expired_;
    MovePlan& plan_;
};

/// The symbolic links of the workspace that lead to what moves, as many as `limit` by name, and the
/// directories of a write that was stopped. git keeps such a link as it is, and the index has
/// neither, so the disk is asked. False: the time was up.
bool find_links(const std::filesystem::path& root, const MoveRequest& request,
                const std::function<bool()>& expired, MovePlan& plan) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::size_t links = 0; // beside the other mentions: that such a one breaks is certain
    const auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator each(root, options, ec), end; !ec && each != end;
         each.increment(ec)) {
        if (expired && expired()) {
            return false;
        }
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
        if (ignored || path_after(request.moves, path) == path) {
            continue;
        }
        if (links == request.mentions) {
            ++plan.more_mentions;
            continue;
        }
        ++links;
        plan.mentions.push_back({core::path_to_utf8(each->path().lexically_relative(root)), 0,
                                 "a symbolic link to " + core::path_to_utf8(target)});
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
    Search search(layouts, std::move(subjects), request.mentions, expired, plan);
    const auto files = snap.files();
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        const auto& file = *files[f];
        bool searched = !expired || !expired();
        if (searched && file.is_config()) {
            searched = search.read({file.path, file.config, nullptr});
        } else if (searched) {
            try {
                const auto text =
                    workspace::read_text_beneath(root, core::path_from_utf8(file.path));
                searched = !text || search.read({file.path, *text, &facts(f)});
            } catch (const core::Error&) { // it cannot be read, which is told as one not searched
                ++plan.unsearched;
            }
        }
        if (!searched) {
            plan.unsearched += files.size() - f;
            plan.links_unread = true;
            return;
        }
    }
    plan.links_unread = !find_links(root, request, expired, plan);
}

} // namespace ulsp::edit::detail
