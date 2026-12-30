// The files whose place says what they are: to move one is to change what it declares, and who
// uses that, which no edit of an import does.
#include "edit/move_spelling.hpp"
#include "engine/index/extract_job.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::edit::detail {
namespace {

using Rule = std::pair<std::string_view, std::string_view>;

/// What the place of a file is in a language where it is something.
constexpr std::array<Rule, 13> kPlaces{{
    {"java", "a class is found by its package and its name, which are the file's path: change its "
             "`package`, and every import of it"},
    {"kotlin", "a declaration is found by its package: change the `package` of the file, and every "
               "import of what it declares"},
    {"scala", "a declaration is found by its package: change the `package` of the file, and every "
              "import of what it declares"},
    {"go", "the directory is the package: change its `package` clause, what the files beside it "
           "take from it, and every use of it from another package"},
    {"rust", "the file is the module that a `mod` names: change the `mod` that declares it, and "
             "every path through it"},
    {"csharp", "no import names a file, and its project decides who sees it: `git mv` it inside "
               "its project, and change its `namespace` if that follows the directory"},
    {"swift", "no import names a file, and its target decides who sees it: `git mv` it inside its "
              "target"},
    {"elixir",
     "a module is found by the name it declares: `git mv` the file, and rename the module "
     "if it is to follow the path"},
    {"erlang", "a file is called what its `-module` says: change that, and every call of it"},
    {"haskell", "a module is called what its path says: change its `module`, and every import"},
    {"elm", "a module is called what its path says: change its `module`, and every import"},
    {"clojure", "a namespace is called what its path says: change its `ns`, and every `require`"},
    {"ocaml", "a module is called what its file is: change every use of it"},
}};

/// Files that declare nothing by their place. What imports one names it by its path.
constexpr std::array<std::string_view, 7> kDocuments{"json", "yaml",    "toml",      "markdown",
                                                     "sql",  "graphql", "dockerfile"};

/// The parts of a Go file's name that say in which builds it is.
std::vector<std::string_view> go_builds(std::string_view path) {
    constexpr std::string_view known =
        " test aix android darwin dragonfly freebsd illumos ios js linux netbsd openbsd plan9 "
        "solaris wasip1 windows 386 amd64 arm arm64 loong64 mips mips64 mips64le mipsle ppc64 "
        "ppc64le riscv64 s390x wasm ";
    auto name = name_of(path);
    name = name.substr(0, name.rfind('.'));
    std::vector<std::string_view> out;
    for (auto at = name.find('_'); at != std::string_view::npos; at = name.find('_')) {
        name.remove_prefix(at + 1);
        const auto part = name.substr(0, name.find('_'));
        if (known.find(" " + std::string(part) + " ") != std::string_view::npos) {
            out.push_back(part);
        }
    }
    return out;
}

} // namespace

std::optional<MoveRefusal> place_refusal(const analysis::extract::FileFacts& facts,
                                         std::string_view from, std::string_view to,
                                         const Layouts& layouts) {
    const std::string_view language = facts.language;
    const auto style = import_style(language);
    const auto ending = [](std::string_view path) {
        const auto name = name_of(path);
        return name.substr(std::min(name.rfind('.'), name.size()));
    };
    const auto* there = indexer::detect_language(layouts.languages, std::string(to), {}, {});
    const auto now = there == nullptr ? std::string_view{} : there->id();
    if (ending(from) != ending(to) && now != language &&
        (style != ImportStyle::script || import_style(now) != style) &&
        !(style == ImportStyle::include && import_style(now) == style)) {
        return MoveRefusal{
            std::string(from) + " is read as " + std::string(language) + ", and " +
                std::string(to) + " would be " +
                (now.empty() ? "of no language ulsp reads" : "read as " + std::string(now)),
            "keep the ending of the name"};
    }
    if (language == "go" && directory_of(from) == directory_of(to) &&
        go_builds(from) == go_builds(to)) {
        return std::nullopt;
    }
    if (const auto rule = std::ranges::find(kPlaces, language, &Rule::first);
        rule != kPlaces.end()) {
        return MoveRefusal{std::string(from) + " cannot be moved by its imports alone: in " +
                               std::string(language) + " " + std::string(rule->second),
                           "make those edits with the move; `rename` with the handle of a symbol "
                           "renames what it is called"};
    }
    if (style == ImportStyle::none && std::ranges::find(kDocuments, language) == kDocuments.end()) {
        return MoveRefusal{std::string(from) + " is " + std::string(language) +
                               ", and how its files name one another when one moves is not known "
                               "here",
                           "`git mv` it, and edit what `relations` with direction importers lists"};
    }
    const auto found = layouts.before.found_by_path(from, facts);
    if (!found.empty() && layouts.after.found_by_path(to, facts).empty()) {
        return MoveRefusal{std::string(from) + " is where `" + found +
                               "` is loaded from by its name" +
                               (language == "php" ? ", as composer.json's PSR-4 rules say"
                                                  : ", as Zeitwerk does") +
                               ", and " + std::string(to) + " is where another name would be",
                           "rename `" + found +
                               "` by its handle too, as the new path spells it, and move the "
                               "file with that"};
    }
    return std::nullopt;
}

} // namespace ulsp::edit::detail
