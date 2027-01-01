#include "index/asked_files.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/index/queries.hpp"
#include "engine/workspace/why_left_out.hpp"
#include "index/explore_terms.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::indexer {
namespace {

/// What a word of a query ends at.
constexpr std::string_view between = " \t\r\n\"'`()[]{}<>,;|=*";

/// Where a word of `query` that may be a path stands.
struct Word {
    std::size_t begin = 0;
    std::size_t size = 0;
};

std::vector<Word> words_of(std::string_view query) {
    std::vector<Word> out;
    for (auto at = query.find_first_not_of(between); at != std::string_view::npos;
         at = query.find_first_not_of(between, at)) {
        const auto end = std::min(query.find_first_of(between, at), query.size());
        out.push_back({at, end - at});
        at = end;
    }
    return out;
}

/// What is in quotes, or all of a query that has none: from `begin` to `end`, with them.
struct Phrase {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::string_view text;
    bool quoted = true;
};

std::vector<Phrase> phrases_of(std::string_view query) {
    constexpr std::string_view quotes = "\"'`";
    constexpr std::size_t most = 32; // each may be asked of every file
    std::vector<Phrase> out;
    for (auto at = query.find_first_of(quotes); at != std::string_view::npos && out.size() < most;
         at = query.find_first_of(quotes, at + 1)) {
        const auto close = query.find(query[at], at + 1);
        if (close == std::string_view::npos) {
            continue; // an apostrophe
        }
        const auto text = query.substr(at + 1, close - at - 1);
        if (text.find_first_of("/\\.") != std::string_view::npos) { // else it is between two
            out.push_back({at, close + 1, text});
        }
    }
    if (query.find_first_of(quotes) == std::string_view::npos) {
        const auto first = std::min(query.find_first_not_of(" \t\r\n"), query.size());
        const auto last = query.find_last_not_of(" \t\r\n") + 1; // npos + 1 is 0
        out.push_back({0, query.size(), query.substr(first, last - std::min(first, last)), false});
    }
    return out;
}

/// `src/till.py` of `src/till.py:12`, of `src/till.py:open` and of `src/till.py?`.
std::string_view path_of(std::string_view word) {
    while (!word.empty() &&
           std::string_view(".,:;?!").find(word.back()) != std::string_view::npos) {
        word.remove_suffix(1);
    }
    const bool drive = word.size() > 2 && word[1] == ':' && (word[2] == '/' || word[2] == '\\');
    const std::size_t from = drive ? 2 : 0;
    return word.substr(0, std::min(word.find(':', from), word.size()));
}

/// The method of a route: what comes after it is one's path.
bool http_method(std::string_view word) {
    constexpr std::array<std::string_view, 7> methods{"GET",    "POST", "PUT",    "PATCH",
                                                      "DELETE", "HEAD", "OPTIONS"};
    return std::ranges::find(methods, word) != methods.end();
}

class Asked {
public:
    Asked(const IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// `text` as the index spells it, where that has such a file, or files in such a directory, and
    /// writes it otherwise. A directory ends in its slash: `app` alone is a name.
    std::optional<std::string> spelled(std::string_view text) const {
        std::string with_slashes(text);
        std::ranges::replace(with_slashes, '\\', '/');
        auto below = path_below(root_, with_slashes);
        if (!below || below->empty() || *below == text) {
            return std::nullopt;
        }
        if (snap_.file_index(*below)) {
            return below;
        }
        const bool directory = has_files(snap_, *below);
        *below += '/';
        return directory && *below != text ? below : std::nullopt;
    }

    /// Whether there is a file or a directory at `text`.
    bool there(std::string_view text) const {
        const auto below = path_below(root_, text);
        std::error_code ec;
        return below && !below->empty() &&
               std::filesystem::exists(
                   std::filesystem::symlink_status(root_ / core::path_from_utf8(*below), ec));
    }

    /// Whether `text`, in quotes, is the path of one source file and no message with one in it
    /// (`cannot read app/till.py`), nor two of them: a directory comes before its first space.
    bool one_source(std::string_view text) const {
        for (auto space = text.find(' '); space != std::string_view::npos;
             space = text.find(' ', space + 1)) {
            const auto until = text.substr(0, space);
            if (until.find('/') == std::string_view::npos || snap_.languages().claims_name(until)) {
                return false;
            }
        }
        return snap_.languages().claims_name(text);
    }

    /// Why the file `text` is not in the index; nullopt where it is, or where that is no file.
    std::optional<AbsentFile> absent(std::string_view text, bool question) const {
        const bool nested = text.find('/') != std::string_view::npos;
        if (text.starts_with('#') || (!nested && text.find('.') == std::string_view::npos)) {
            return std::nullopt;
        }
        const auto below = path_below(root_, text);
        const bool source = snap_.languages().claims_name(text);
        std::error_code ec;
        const auto found =
            below && !below->empty()
                ? std::filesystem::symlink_status(root_ / core::path_from_utf8(*below), ec)
                : std::filesystem::file_status();
        const bool there = std::filesystem::exists(found);
        // Else `node.js` of a question, `callHierarchy/incomingCalls`.
        if (!there && (!source || (question && !nested))) {
            return std::nullopt;
        }
        // A file that is there is meant, whatever else has its name; `src/shop` is its files.
        const bool alone = there && !std::filesystem::is_directory(found);
        const auto known = [&](std::string_view path) {
            return !files_called(snap_, path).empty();
        };
        if (alone && below
                ? snap_.file_index(*below).has_value()
                : (below && known(*below)) || known(text) || !resolve_symbol(snap_, text).empty()) {
            return std::nullopt;
        }
        AbsentFile out{.path = std::string(text), .called = namesakes(text)};
        out.why = !below            ? "it is outside of the workspace"
                  : there || nested ? why(*below)
                                    : "no indexed file is called so";
        return out;
    }

private:
    std::string why(const std::string& path) const {
        const auto reads = [this](std::string_view name, std::string_view text) {
            return snap_.languages().detect(name, text) != nullptr;
        };
        return workspace::why_left_out(root_, path, reads);
    }

    /// The files whose name is that of `text` in any case.
    std::vector<std::uint32_t> namesakes(std::string_view text) const {
        constexpr std::size_t most = 5;
        const auto name_of = [](std::string_view path) { return path.substr(path.rfind('/') + 1); };
        const auto lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
        std::vector<std::uint32_t> out;
        for (std::uint32_t f = 0; f < snap_.files().size() && out.size() < most; ++f) {
            if (std::ranges::equal(name_of(snap_.files()[f]->path), name_of(text), {}, lower,
                                   lower)) {
                out.push_back(f);
            }
        }
        return out;
    }

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
};

} // namespace

std::vector<std::uint32_t> files_called(const IndexSnapshot& snap, std::string_view text) {
    if (const auto file = snap.file_index(text)) {
        return {*file};
    }
    while (text.ends_with('/')) {
        text.remove_suffix(1);
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const std::string_view path = snap.files()[f]->path;
        const bool ends = path.size() > text.size() && path.ends_with(text) &&
                          path[path.size() - text.size() - 1] == '/';
        if (!text.empty() && (ends || is_within(path, text))) {
            out.push_back(f);
        }
    }
    return out;
}

static void add_absent(AskedFiles& out, AbsentFile absent) {
    if (std::ranges::none_of(out.absent,
                             [&](const AbsentFile& other) { return other.path == absent.path; })) {
        out.absent.push_back(std::move(absent));
    }
}

/// Takes the paths that are several words (`app/my tools.py`, `app/(shop)/page.tsx`) out of
/// `query`, into `out`: what is left of it. What stands behind one is asked for in it: `open` of
/// `"app/my tools.py:open"`.
static std::string without_spaced(const IndexSnapshot& snap, const Asked& asked,
                                  std::string_view query, bool question, AskedFiles& out) {
    std::string rest;
    std::size_t taken = 0;
    for (const Phrase& phrase : phrases_of(query)) {
        const auto path = path_of(phrase.text);
        if (phrase.begin < taken || path.find_first_of(between) == std::string_view::npos ||
            path.find_first_of("/\\.") == std::string_view::npos) {
            continue;
        }
        auto spelled = asked.spelled(path).value_or(std::string(path));
        const auto absent = [&] { return asked.absent(path, question); };
        // `"app/(shop)/page.tsx"`, and not `"a.py,b.py"` or `"path=a.py"`.
        const bool sought =
            phrase.quoted && (path.find(' ') != std::string_view::npos ||
                              path.find_first_of("\"'`<>,;|=*") == std::string_view::npos);
        if (auto here = asked.there(path) ? absent() : std::nullopt) {
            add_absent(out, std::move(*here)); // whatever else ends in it
        } else if (!files_called(snap, spelled).empty()) {
            out.spaced.push_back(std::move(spelled));
        } else if (auto gone = sought && asked.one_source(path) ? absent() : std::nullopt) {
            add_absent(out, std::move(*gone));
        } else {
            continue; // a message, a question with a file in it, two files, or a call
        }
        rest += query.substr(taken, phrase.begin - taken);
        const auto behind = phrase.text.substr(path.size());
        const bool names = behind.starts_with(':') &&
                           behind.find_first_not_of("0123456789:-") != std::string_view::npos;
        rest += names ? " " + std::string(behind.substr(1)) : " ";
        taken = phrase.end;
    }
    rest += query.substr(taken);
    return rest;
}

AskedFiles asked_files(const IndexSnapshot& snap, const std::filesystem::path& root,
                       std::string_view query, bool question) {
    const Asked asked(snap, root);
    AskedFiles out;
    const std::string unspaced = without_spaced(snap, asked, query, question, out);
    query = unspaced;
    const auto words = words_of(query);
    std::size_t taken = 0;
    std::string_view before;
    for (const Word& word : words) {
        const auto whole = query.substr(word.begin, word.size);
        const auto path = path_of(whole);
        const bool route = http_method(std::exchange(before, whole));
        if (route || path.empty() || whole.find("://") != std::string_view::npos ||
            is_filler(path)) {
            continue;
        }
        if (const auto spelled = asked.spelled(path)) {
            out.query += query.substr(taken, word.begin - taken);
            out.query += *spelled;
            taken = word.begin + path.size();
            continue;
        }
        if (auto absent = asked.absent(path, question)) {
            add_absent(out, std::move(*absent));
        }
    }
    out.query += query.substr(taken);
    return out;
}

} // namespace ulsp::indexer
