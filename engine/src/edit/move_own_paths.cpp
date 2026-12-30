// The strings of a file that moves which name something by its old place: `vi.mock("./dep")`,
// `new URL("./dep.ts", import.meta.url)`, a page's `<img src="i.png">`. They are listed, not
// written: whether one is read from where the file is or from where the program is started, only
// its reader knows.
#include "edit/move_leads.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <system_error>

namespace ulsp::edit::detail {
namespace {

bool in_a_path(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
           u >= 0x80U || std::string_view("_-./@~+").find(c) != std::string_view::npos;
}

class OwnPaths {
public:
    OwnPaths(const Layouts& layouts, const std::filesystem::path& root, std::string_view from,
             const analysis::extract::FileFacts* facts)
        : layouts_(layouts), root_(root), from_(from), to_(path_after(layouts.moves, from)),
          facts_(facts) {}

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
        auto end = at + 1;
        while (end < text.size() && in_a_path(text[end])) {
            ++end;
        }
        const auto said = text.substr(at + 1, end - at - 1);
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
        if (line == told || judged || !own.parts(said)) {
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
