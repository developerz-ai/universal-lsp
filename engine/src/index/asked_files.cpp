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

/// Where a word of `query` that may be a path stands.
struct Word {
    std::size_t begin = 0;
    std::size_t size = 0;
};

std::vector<Word> words_of(std::string_view query) {
    constexpr std::string_view between = " \t\r\n\"'`()[]{}<>,;|=*";
    std::vector<Word> out;
    for (auto at = query.find_first_not_of(between); at != std::string_view::npos;
         at = query.find_first_not_of(between, at)) {
        const auto end = std::min(query.find_first_of(between, at), query.size());
        out.push_back({at, end - at});
        at = end;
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

    /// `text` as the index spells it, where that has such a file and writes it otherwise.
    std::optional<std::string> spelled(std::string_view text) const {
        std::string with_slashes(text);
        std::ranges::replace(with_slashes, '\\', '/');
        auto below = path_below(root_, with_slashes);
        return below && *below != text && snap_.file_index(*below) ? below : std::nullopt;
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

AskedFiles asked_files(const IndexSnapshot& snap, const std::filesystem::path& root,
                       std::string_view query, bool question) {
    const Asked asked(snap, root);
    const auto words = words_of(query);
    AskedFiles out;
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
        auto absent = asked.absent(path, question);
        if (absent && std::ranges::none_of(out.absent, [&](const AbsentFile& other) {
                return other.path == absent->path;
            })) {
            out.absent.push_back(std::move(*absent));
        }
    }
    out.query += query.substr(taken);
    return out;
}

} // namespace ulsp::indexer
