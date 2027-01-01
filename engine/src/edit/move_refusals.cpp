// The files whose place says what they are: to move one is to change what it declares, and who
// uses that, which no edit of an import does. And what the name of one says beside that.
#include "edit/move_spelling.hpp"
#include "engine/index/extract_job.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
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

/// Whether ` name ` is one of `names`, each between two spaces.
bool is_listed(std::string_view names, std::string_view name) {
    return !name.empty() && names.find(" " + std::string(name) + " ") != std::string_view::npos;
}

/// What the name of a Go file says of the builds it is in: go/build's goodOSArchFile, and that
/// files called `_x.go` and `.x.go` are in none.
struct GoBuilds {
    bool ignored = false;
    bool test = false;
    std::string_view system;
    std::string_view machine;

    friend bool operator==(const GoBuilds&, const GoBuilds&) = default;
};

/// Only its end counts, `_test` left out: `till_linux_helper.go` is in every build, and so is
/// `linux.go`, for what stands before the first `_` is a name.
GoBuilds go_builds(std::string_view path) {
    constexpr std::string_view systems =
        " aix android darwin dragonfly freebsd hurd illumos ios js linux nacl netbsd openbsd plan9 "
        "solaris wasip1 windows zos ";
    constexpr std::string_view machines =
        " 386 amd64 amd64p32 arm arm64 arm64be armbe loong64 mips mips64 mips64le mips64p32 "
        "mips64p32le mipsle ppc ppc64 ppc64le riscv riscv64 s390 s390x sparc sparc64 wasm ";
    auto name = name_of(path);
    GoBuilds out;
    out.ignored = name.starts_with('_') || name.starts_with('.');
    out.test = name.ends_with("_test.go");
    name = name.substr(0, name.find('.'));
    const auto first = name.find('_');
    name.remove_prefix(std::min(first, name.size()));
    // The last word behind a `_`; empty: there is none.
    const auto take = [&name] {
        const auto at = name.rfind('_');
        const auto word = at == std::string_view::npos ? std::string_view{} : name.substr(at + 1);
        name = name.substr(0, std::min(at, name.size()));
        return word;
    };
    auto last = take();
    if (last == "test") {
        last = take();
    }
    if (is_listed(machines, last)) {
        out.machine = last;
        last = take();
    }
    out.system = is_listed(systems, last) ? last : std::string_view{};
    return out;
}

/// The system whose files a build for `system` takes too: go/build's matchTag.
std::string_view wider(std::string_view system) {
    return system == "android"   ? "linux"
           : system == "illumos" ? "solaris"
           : system == "ios"     ? "darwin"
                                 : system;
}

/// Whether one build may have both: `a_linux.go` and `b_windows.go` never meet, and those of a test
/// come behind all others, whatever they are called.
bool are_built_together(const GoBuilds& a, const GoBuilds& b) {
    const auto agree = [](std::string_view one, std::string_view other) {
        return one.empty() || other.empty() || one == other;
    };
    return !a.ignored && !b.ignored && a.test == b.test && agree(a.machine, b.machine) &&
           (agree(a.system, b.system) || wider(a.system) == b.system ||
            a.system == wider(b.system));
}

bool has_init(const analysis::extract::FileFacts& facts) {
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] == analysis::extract::DefKind::function &&
            defs.parent[d] == analysis::extract::kNone && facts.str(defs.name[d]) == "init") {
            return true;
        }
    }
    return false;
}

} // namespace

void tell_init_order(
    const indexer::IndexSnapshot& snap, const std::vector<PathMove>& moves,
    const std::function<const analysis::extract::FileFacts&(std::uint32_t file)>& facts,
    MovePlan& plan) {
    const auto& files = snap.files();
    const auto is_go = [&](std::uint32_t f) {
        return !files[f]->is_config() && files[f]->language() == "go";
    };
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        const auto& from = files[f]->path;
        const auto to = path_after(moves, from);
        if (to == from || !is_go(f) || !has_init(facts(f))) {
            continue;
        }
        for (std::uint32_t o = 0; o < files.size(); ++o) {
            const auto& other = files[o]->path;
            const auto there = path_after(moves, other);
            const bool first = from < other;
            if (o == f || !is_go(o) || directory_of(other) != directory_of(from) ||
                first == (to < there) || !are_built_together(go_builds(to), go_builds(there)) ||
                facts(o).package != facts(f).package || !has_init(facts(o))) {
                continue;
            }
            std::string change = "the `init` of ";
            change += to;
            change += first ? " will run after that of " : " will run before that of ";
            change += there;
            change += first ? ", and runs before it now" : ", and runs after it now";
            change += ": Go takes the files of a package in the order of their names";
            plan.changes.push_back(std::move(change));
            break; // one is enough to look at the package
        }
    }
}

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

namespace ulsp::edit {

bool declares_by_place(std::string_view language) noexcept {
    return std::ranges::find(detail::kPlaces, language, &detail::Rule::first) !=
           detail::kPlaces.end();
}

} // namespace ulsp::edit
