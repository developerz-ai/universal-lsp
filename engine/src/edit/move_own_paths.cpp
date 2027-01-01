// The strings of a file that moves which name something by its old place: `vi.mock("./dep")`,
// `new URL("./dep.ts", import.meta.url)`, a page's `<img src="i.png">`. They are listed, not
// written: whether one is read from where the file is or from where the program is started, only
// its reader knows.
#include "edit/move_leads.hpp"
#include "edit/text_places.hpp"
#include "engine/core/path_encoding.hpp"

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
        } else if (c >= '1' && c <= '9') { // `dirname(__DIR__, 2)`; PHP takes no 0
            const auto digits = rest.substr(0, rest.find_first_not_of("0123456789"));
            constexpr std::size_t most = 2; // no path has a hundred directories
            if (digits.size() > most) {
                return std::nullopt;
            }
            std::size_t levels = 0;
            for (const char digit : digits) {
                levels = levels * 10 + static_cast<std::size_t>(digit - '0');
            }
            up += levels - 1;
            rest.remove_prefix(digits.size() - 1);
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

bool find_own_paths(const Layouts& layouts, const std::filesystem::path& root,
                    const SearchedFile& file, const std::function<bool()>& expired,
                    std::vector<PathMention>& out) {
    constexpr std::string_view open = "\"'`(";
    constexpr std::string_view close = "\"'`)";
    const auto text = file.text;
    const OwnPaths own(layouts, root, file.path, file.facts);
    const auto imports =
        file.facts == nullptr ? std::nullopt : std::optional<ImportRanges>(*file.facts);
    LineAt line(text);
    std::uint32_t told = 0; // the last line that is listed
    for (auto at = text.find_first_of(open); at != std::string_view::npos;
         at = text.find_first_of(open, at + 1)) {
        auto begin = at + 1;
        std::optional<std::size_t> up; // it is behind a directory of the file
        if (const auto code = text.substr(begin, 160);
            code.starts_with("${") || code.starts_with("#{")) { // `${__dirname}/data.txt`
            const auto brace = code.find('}');
            if (brace != std::string_view::npos) {
                up = climbs(code.substr(2, brace - 2));
            }
            begin += up ? brace + 1 : 0;
        }
        auto end = begin;
        while (end < text.size() && in_a_path(text[end])) {
            ++end;
        }
        // `q.html#top` and `./work?url`: up to there it is a path.
        const auto rest = text.find_first_of("\"'`()\n", end);
        const char closed = close[open.find(text[at])];
        const auto beside = text.substr(begin, 3);
        if (rest != std::string_view::npos && text[rest] == closed && text[end] == ' ' &&
            (beside.starts_with("./") || beside == "../")) {
            // `./my data.txt`: whether that is there the disk says
            end = std::min(rest, text.find_first_of("?#", end));
        }
        const auto said = text.substr(begin, end - begin);
        const char last = end < text.size() ? text[end] : '\0';
        if (said.empty() ||
            (last != closed && ((last != '?' && last != '#') || rest == std::string_view::npos ||
                                text[rest] != closed))) {
            continue;
        }
        line.go(at);
        if (line.number() == told || (imports && imports->hold(at))) {
            continue;
        }
        if (expired && expired()) { // the disk is asked for each
            return false;
        }
        if (said.starts_with('/') && !up) {
            up = joined_to(text, line.begin(), at);
        }
        if (up ? own.parts(said, *up) : own.parts(said)) {
            told = line.number();
            out.push_back({std::string(file.path), told, shown_line(text, line.begin())});
        }
    }
    return true;
}

} // namespace ulsp::edit::detail
