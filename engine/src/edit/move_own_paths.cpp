// The strings of a file that moves which name something by its old place: `vi.mock("./dep")`,
// `new URL("./dep.ts", import.meta.url)`, a page's `<img src="i.png">`. They are listed, not
// written: whether one is read from where the file is or from where the program is started, only
// its reader knows.
#include "edit/move_leads.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <system_error>

namespace ulsp::edit::detail {
namespace {

bool in_a_path(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
           u >= 0x80U || std::string_view("_-./@~+").find(c) != std::string_view::npos;
}

bool in_a_name(char c) {
    return in_a_path(c) ? c != '/' && c != '@' && c != '~' && c != '+' : c == ':' || c == '\\';
}

/// How many directories above that of the file `code` is, which ends with it: 0 for `__dirname`, 1
/// for `dirname(__DIR__)` and `dirname(dirname(__FILE__))`. nullopt: it is none of the file's.
std::optional<std::size_t> climbs(std::string_view code) {
    constexpr std::array<std::string_view, 8> words{
        "__dirname",  "__DIR__",  "__dir__",  "import.meta.dirname", // directories, then the file
        "__filename", "__FILE__", "__file__", "import.meta.filename"};
    constexpr std::size_t window = 160; // a bundle is one line
    code.remove_prefix(code.size() - std::min(code.size(), window));
    std::size_t at = std::string_view::npos;
    std::size_t end = 0;
    bool file = false;
    for (std::size_t w = 0; w < words.size(); ++w) {
        const auto found = code.rfind(words.at(w));
        if (found != std::string_view::npos && found + words.at(w).size() > end) {
            at = found;
            end = found + words.at(w).size();
            file = w >= words.size() / 2;
        }
    }
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    std::size_t up = 0;
    auto before = code.substr(0, at);
    for (auto rest = code.substr(end); !rest.empty(); rest.remove_prefix(1)) {
        const char c = rest.front();
        if (c == ')') { // of a call around it, whose name stands before
            while (before.ends_with(' ')) {
                before.remove_suffix(1);
            }
            if (!before.ends_with('(')) {
                return std::nullopt;
            }
            before.remove_suffix(1);
            const auto whole = before;
            while (!before.empty() && in_a_name(before.back())) {
                before.remove_suffix(1);
            }
            up += whole.ends_with("dirname") ? 1U : 0U;
        } else if (c >= '2' && c <= '9') { // `dirname(__DIR__, 2)`
            up += static_cast<std::size_t>(c - '1');
        } else if (c != ' ' && c != ',') {
            return std::nullopt;
        }
    }
    return !file ? std::optional(up) : up == 0 ? std::nullopt : std::optional(up - 1);
}

/// What climbs() says of the code before the string at `quote`, which it is put together with.
std::optional<std::size_t> joined_to(std::string_view text, std::size_t line, std::size_t quote) {
    auto code = text.substr(line, quote - line);
    const auto trim = [&] {
        while (code.ends_with(' ')) {
            code.remove_suffix(1);
        }
    };
    trim();
    if (!code.ends_with('+') && !code.ends_with('.')) {
        return std::nullopt;
    }
    code.remove_suffix(1);
    trim();
    return climbs(code);
}

class OwnPaths {
public:
    OwnPaths(const Layouts& layouts, const std::filesystem::path& root, std::string_view from,
             const analysis::extract::FileFacts* facts)
        : layouts_(layouts), root_(root), from_(from), to_(path_after(layouts.moves, from)),
          facts_(facts) {}

    /// The same of a path that is put behind the directory `up` above that of the file.
    bool parts(std::string_view path, std::size_t up) const {
        std::string from_here;
        for (; up != 0; --up) {
            from_here += "../";
        }
        path.remove_prefix(std::min(path.find_first_not_of('/'), path.size()));
        from_here += path;
        const auto old = joined(directory_of(from_), from_here);
        return !path.empty() && old && is_there(*old) &&
               joined(directory_of(to_), from_here) != path_after(layouts_.moves, *old);
    }

    /// Whether `path`, a string of the file, names something else or nothing from its new place.
    bool parts(std::string_view path) const {
        const auto name = name_of(path);
        const bool dotted = path.starts_with("./") || path.starts_with("../");
        if (path.starts_with('/') || name.empty() || name == "." ||
            (!dotted && (name.find('.') == std::string_view::npos || name.starts_with('.')))) {
            return false;
        }
        const auto old = joined(directory_of(from_), path);
        if (!old || old->empty()) {
            return false;
        }
        if (is_there(*old)) {
            return joined(directory_of(to_), path) != path_after(layouts_.moves, *old);
        }
        if (!dotted || facts_ == nullptr || import_style(facts_->language) != ImportStyle::script) {
            return false;
        }
        const auto was = named(layouts_.before, from_, path); // `./dep`, which is dep.ts
        return !was.empty() &&
               named(layouts_.after, to_, path) !=
                   std::vector<std::string>{path_after(layouts_.moves, was.front())};
    }

private:
    bool is_there(const std::string& path) const {
        std::error_code ec;
        return layouts_.before.has(path) ||
               std::filesystem::exists(root_ / core::path_from_utf8(path), ec);
    }

    std::vector<std::string> named(const analysis::resolve::ImportFiles& files,
                                   std::string_view importer, std::string_view spec) const {
        return Leads::lead(files,
                           {.language = import_language(facts_->language),
                            .importer = importer,
                            .spec = spec,
                            .taken = {},
                            .facts = facts_},
                           ImportStyle::script, false)
            .files;
    }

    const Layouts& layouts_;
    const std::filesystem::path& root_;
    std::string_view from_;
    std::string to_;
    const analysis::extract::FileFacts* facts_;
};

} // namespace

void find_own_paths(const Layouts& layouts, const std::filesystem::path& root,
                    std::string_view path, std::string_view text,
                    const analysis::extract::FileFacts* facts, std::vector<PathMention>& out) {
    constexpr std::string_view open = "\"'`(";
    constexpr std::string_view close = "\"'`)";
    const OwnPaths own(layouts, root, path, facts);
    std::size_t line = 0; // where the line of `at` begins, looked for behind `seen`: a bundle is
    std::size_t seen = 0; // one line of a megabyte
    std::size_t told = std::string_view::npos; // the last line that is listed
    for (auto at = text.find_first_of(open); at != std::string_view::npos;
         at = text.find_first_of(open, at + 1)) {
        auto begin = at + 1;
        std::optional<std::size_t> up; // it is behind a directory of the file
        if (const auto code = text.substr(begin, 160);
            code.starts_with("${") || code.starts_with("#{")) { // `${__dirname}/data.txt`
            const auto brace = code.find('}');
            up = brace == std::string_view::npos ? std::nullopt : climbs(code.substr(2, brace - 2));
            begin += up ? brace + 1 : 0;
        }
        auto end = begin;
        while (end < text.size() && in_a_path(text[end])) {
            ++end;
        }
        const auto said = text.substr(begin, end - begin);
        // `q.html#top` and `./work?url`: up to there it is a path.
        const auto rest = text.find_first_of("\"'`()\n", end);
        const char last = end < text.size() ? text[end] : '\0';
        const char closed = close[open.find(text[at])];
        if (said.empty() ||
            (last != closed && ((last != '?' && last != '#') || rest == std::string_view::npos ||
                                text[rest] != closed))) {
            continue;
        }
        if (const auto end_of_one = text.substr(seen, at - seen).rfind('\n');
            end_of_one != std::string_view::npos) {
            line = seen + end_of_one + 1;
        }
        seen = at;
        const bool judged =
            facts != nullptr && std::ranges::any_of(facts->imports.range, [&](const auto& range) {
                return range.bytes.begin <= at && at < range.bytes.end;
            });
        if (said.starts_with('/') && !up) {
            up = joined_to(text, line, at);
        }
        if (line == told || judged || !(up ? own.parts(said, *up) : own.parts(said))) {
            continue;
        }
        told = line;
        out.push_back(mention_at(path, text, line));
    }
}

PathMention mention_at(std::string_view path, std::string_view text, std::size_t line) {
    constexpr std::size_t longest = 160;
    auto code = core::one_line(std::string(text.substr(line, text.find('\n', line) - line)));
    code.erase(0, std::min(code.find_first_not_of(" \t"), code.size()));
    const auto before = text.begin() + static_cast<std::ptrdiff_t>(line);
    return {std::string(path),
            static_cast<std::uint32_t>(1 + std::count(text.begin(), before, '\n')),
            std::string(core::utf8::head(code, longest))};
}

} // namespace ulsp::edit::detail
