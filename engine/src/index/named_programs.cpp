#include "index/named_programs.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/index/beside_code.hpp"
#include "index/file_text.hpp"
#include "index/name_pages.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {
namespace {

/// Places of one name that are followed.
constexpr std::size_t most_places = 200;

/// What the file is called, without its extension: `show` of `tools/show.py`.
std::string_view stem_of(std::string_view path) {
    const auto name = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
}

/// The directory it is in: `tools`; empty at the root.
std::string_view directory_of(std::string_view path) {
    const auto slash = path.rfind('/');
    if (slash == std::string_view::npos) {
        return {};
    }
    const auto above = path.substr(0, slash);
    return above.substr(above.rfind('/') + 1);
}

/// Whether what follows the name of a directory goes on to any file in it: `tools/*`,
/// `"tools" / name`, `tools/${name}`.
bool goes_through(std::string_view text, std::size_t end) {
    if (end >= text.size()) {
        return false;
    }
    const char next = text[end];
    return next == '"' || next == '\'' || next == '`' ||
           (next == '/' && (end + 1 == text.size() || !name_byte(text[end + 1])));
}

/// `.github/`, `.claude/`: what is set up there is run by a service or an editor, and by no test.
bool for_a_tool(std::string_view path) {
    return (path.starts_with('.') && path.find('/') != std::string_view::npos) ||
           path.find("/.") < path.rfind('/');
}

/// Whether a string of its line is open at a place of `text`. Asked of in the order of the text,
/// which is then gone through once: a bundle is one line, with a common word at each step.
class OpenStrings {
public:
    explicit OpenStrings(std::string_view text) : text_(text) {}

    bool at(std::size_t place) {
        constexpr std::string_view quotes = "\"'`";
        for (; at_ < place; ++at_) {
            if (text_[at_] == '\n') {
                open_ = 0;
            } else if (const auto quote = quotes.find(text_[at_]);
                       quote != std::string_view::npos) {
                open_ ^= 1U << quote;
            }
        }
        return open_ != 0;
    }

private:
    std::string_view text_;
    std::size_t at_ = 0;
    unsigned open_ = 0; // a bit for each kind of quote, set after an odd number of them
};

/// Whether the word from `begin` to `end` stands where the name of a file does: next to a quote, a
/// slash or a dot, or somewhere in a string of its line. `end` of `"builder/end.ru"` does, and no
/// `end` of a method.
bool names_a_file(std::string_view text, std::size_t begin, std::size_t end, OpenStrings& strings) {
    constexpr std::string_view beside = "\"'`/.";
    if ((begin != 0 && beside.find(text[begin - 1]) != std::string_view::npos) ||
        (end < text.size() && beside.find(text[end]) != std::string_view::npos)) {
        return true;
    }
    return strings.at(begin);
}

/// Where a name was found. A word that is everywhere (`end`, `config`) is looked at only where it
/// can be a file's.
struct Found {
    std::vector<NamedPrograms::Starts::Place> any;
    std::vector<NamedPrograms::Starts::Place> as_file;
    bool in_data = false; // a build or a list of programs has it
    bool in_data_as_file = false;

    NamedPrograms::Starts starts() && {
        const bool common = any.size() > most_places;
        auto& places = common ? as_file : any;
        const bool open = (common ? in_data_as_file : in_data) || places.size() > most_places;
        return {.places = std::move(places), .open = open};
    }
};

struct Wanted {
    std::string_view name; // all of it: `post-edit`
    std::size_t program = 0;
    bool directory = false;
};

/// The first word of a name, by which it is found: `post` of `post-edit`.
std::string_view first_word(std::string_view name) {
    const auto end = std::ranges::find_if_not(name, [](char c) { return name_byte(c); });
    return name.substr(0, static_cast<std::size_t>(end - name.begin()));
}

} // namespace

bool NamedPrograms::has(std::uint32_t file) {
    const auto [at, fresh] = known_.try_emplace(file, false);
    if (fresh) {
        at->second = look(file);
    }
    return at->second;
}

bool NamedPrograms::look(std::uint32_t file) {
    const auto& record = *snap_.files()[file];
    const auto language = record.language();
    if (record.is_config() || is_data(language) || analysis::index::is_document(language) ||
        analysis::extract::is_page(language)) {
        return false;
    }
    if (entrypoints_.named(language, record.path)) {
        return true;
    }
    if (entrypoints_.file_below(language, record.path)) {
        return false; // `bin/shop`: a package installs it by a name of its own
    }
    const FileText held({.root = root_}, record.path);
    const auto text = held.view();
    return text.starts_with("#!") ||
           std::ranges::any_of(entrypoints_.marks(language),
                               [&](const std::string& mark) { return has_word(text, mark); });
}

bool NamedPrograms::called_by_directory(std::uint32_t file) const {
    const auto& record = *snap_.files()[file];
    const auto* language = snap_.languages().find_by_name(record.language());
    return !directory_of(record.path).empty() &&
           (stem_of(record.path) == "main" ||
            (language != nullptr && language->spec().rules.receivers.directory_package));
}

std::vector<NamedPrograms::Starts>
NamedPrograms::starts_of(std::span<const std::uint32_t> files,
                         const std::function<bool()>& expired) const {
    std::vector<Starts> out(files.size());
    std::vector<Found> found(files.size());
    std::unordered_map<std::string_view, std::vector<Wanted>> wanted;      // by first word
    std::unordered_map<std::string_view, std::vector<std::size_t>> beside; // by whole directory
    const auto whole_directory = [](std::string_view path) {
        return path.substr(0, path.rfind('/') + 1); // npos + 1 is 0
    };
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string_view path = snap_.files()[files[i]]->path;
        const auto directory = directory_of(path);
        const bool by_directory = called_by_directory(files[i]);
        const auto name = by_directory ? directory : stem_of(path);
        if (first_word(name).empty()) {
            out[i].open = true; // `-.py`: a name no text is searched for
            continue;
        }
        wanted[first_word(name)].push_back({name, i, false});
        if (!by_directory && !first_word(directory).empty()) {
            wanted[first_word(directory)].push_back({directory, i, true});
        }
        if (by_directory) {
            beside[whole_directory(path)].push_back(i);
        }
    }
    // `go run .`: a test beside it need not write anything.
    for (std::uint32_t file = 0; !beside.empty() && file < snap_.files().size(); ++file) {
        const auto programs = beside.find(whole_directory(snap_.files()[file]->path));
        if (programs != beside.end() && tests_.is_test(file)) {
            for (const auto i : programs->second) {
                found[i].any.push_back({file, 0});
                found[i].as_file.push_back({file, 0});
            }
        }
    }
    for (std::uint32_t file = 0; !files.empty() && file < snap_.files().size(); ++file) {
        const auto& record = *snap_.files()[file];
        if (analysis::index::is_document(record.language())) {
            continue; // it says how to start one, and starts none
        }
        const bool data = record.is_config() || is_data(record.language()) ||
                          record.language() == "make" || record.language() == "cmake";
        if (data && for_a_tool(record.path)) {
            continue;
        }
        if (expired && expired()) {
            std::ranges::for_each(out, [](Starts& each) { each.unread = true; });
            return out;
        }
        const FileText held({.root = root_}, record.path);
        const auto text = held.view();
        OpenStrings strings(text);
        for (std::size_t at = 0; at < text.size();) {
            if (!name_byte(text[at])) {
                ++at;
                continue;
            }
            const auto word = first_word(text.substr(at));
            const auto here = at;
            at += word.size();
            const auto asked = wanted.find(word);
            if (asked == wanted.end()) {
                continue;
            }
            for (const Wanted& each : asked->second) {
                const auto end = here + each.name.size();
                if (file == files[each.program] ||
                    text.substr(here, each.name.size()) != each.name ||
                    !whole_word(text, here, end) ||
                    (each.directory && (data || !goes_through(text, end)))) {
                    continue;
                }
                Found& of = found[each.program];
                const bool as_file = names_a_file(text, here, end, strings);
                if (data) {
                    of.in_data = true;
                    of.in_data_as_file = of.in_data_as_file || as_file;
                    continue;
                }
                const Starts::Place place{file, static_cast<std::uint32_t>(here)};
                if (of.any.size() <= most_places) {
                    of.any.push_back(place);
                }
                if (as_file && of.as_file.size() <= most_places) {
                    of.as_file.push_back(place);
                }
            }
        }
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (!out[i].open) {
            out[i] = std::move(found[i]).starts();
        }
    }
    return out;
}

} // namespace ulsp::indexer
