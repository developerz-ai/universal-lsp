// How an import that has to lead to another place is written: the spellings that keep the style
// it has, best first. None is taken for what it says: move_plan.cpp resolves each.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_SPELLING_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_SPELLING_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/import_files.hpp"
#include "analysis/resolve/project_config.hpp"
#include "edit/workspace_links.hpp"
#include "engine/edit/move_plan.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {

/// How a language's imports say a file.
enum class ImportStyle : std::uint8_t {
    none,   // by what files declare, or in no way known here
    script, // ECMAScript modules, in components and pages too
    python,
    include, // C and C++
    path,    // what the plugin's `imports.resolvers` read as a path
};

ImportStyle import_style(std::string_view language) noexcept;

/// The language whose rules read the imports of a file of `language`.
std::string_view import_language(std::string_view language) noexcept;

/// `src/a` for `src/a/b.ts`; "" for what stands in the root.
std::string_view directory_of(std::string_view path) noexcept;
/// `b.ts` for `src/a/b.ts`.
std::string_view name_of(std::string_view path) noexcept;

/// `dir` and then `path`, with `.` and `..` folded; nullopt when it leaves the workspace.
std::optional<std::string> joined(std::string_view dir, std::string_view path);
/// How `path` is said from the directory `dir`: `../b/c.ts`, `c.ts`, and `` for `dir` itself.
std::string relative_to(std::string_view dir, std::string_view path);

/// `path`, which is said from the directory of the file, with `./` where `like` had it. Not for a
/// script, whose `till` is no path.
std::string dotted_like(std::string_view like, const std::string& path);

/// The directory of a file as PHP has it, and as the spec of `require __DIR__ . "/till.php"`
/// begins.
inline constexpr std::string_view kHere = "__DIR__";
/// Whether `text` is of such a statement: a string may spell the word too.
bool is_from_here(const analysis::resolve::ImportText& text);
/// How PHP is told `path`, which is said from the directory of the file, where `was` stood: it
/// looks for `../dep.php` where the program was started, and for `dep.php` beside the file too.
std::string php_path(const analysis::resolve::ImportText& was, const std::string& path);

/// Whether `spec` is what Python calls the file at `importer` itself. The resolver has that file
/// among what `import aiohttp` in an aiohttp.py may be, and as a rule it is the library.
bool is_own_name(std::string_view spec, std::string_view importer) noexcept;

/// Whether what an import of `language` names is a URL to who reads it.
bool is_url(std::string_view language) noexcept;

/// Where what is at `path` after `moves` was before them.
std::string path_before(const std::vector<PathMove>& moves, std::string_view path);

/// The two layouts of the workspace.
struct Layouts {
    const std::filesystem::path& root;
    const analysis::parse::LanguageRegistry& languages;
    const analysis::resolve::ProjectConfig& project;
    const analysis::resolve::ProjectConfig& project_after;
    const analysis::resolve::ImportFiles& before;
    const analysis::resolve::ImportFiles& after;
    const std::vector<PathMove>& moves;
    /// The facts of the file that is at `path` now; null: none that is indexed.
    std::function<const analysis::extract::FileFacts*(std::string_view path)> facts;
};

/// One import that has to be written anew.
struct StaleImport {
    analysis::resolve::ImportText was;
    std::string importer; // where the file it is in stands after the move
    std::string target;   // what it led to
    std::string now;      // where that is after the move
};

/// What stands in place of its spec. A query (`./worker?url`) is not part of either.
std::vector<std::string> script_spellings(const StaleImport& import, const Layouts& layouts);
std::vector<std::string> include_spellings(const StaleImport& import, const Layouts& layouts);
std::vector<std::string> path_spellings(const StaleImport& import, const Layouts& layouts);

/// Whether a compiler reads `spec` as `target` too. The resolver is more forgiving of an
/// extension: to it `./till.js` is `till/index.ts`.
bool script_names(std::string_view spec, std::string_view target);

/// How an include finds its file: the first that does decides, so a later one is a weaker claim.
enum class IncludeWay : std::uint8_t { beside, directory, only_one, none };

/// `angled`: `#include <...>`, for which no compiler looks beside the file.
IncludeWay include_way(std::string_view spec, bool angled, std::string_view importer,
                       std::string_view target, const analysis::resolve::ProjectConfig& project);

/// The header that a compiler finds for `spec` before it gets to `target`, in an include directory
/// outside of the workspace: on this disk, for no index has it. Empty: there is none.
std::string outside_header(std::string_view spec, bool angled, std::string_view importer,
                           std::string_view target,
                           const analysis::resolve::ProjectConfig& project);

/// Why the file at `from`, whose facts those are, cannot go to `to` whatever is done to imports:
/// its place says what it declares, or nothing here knows how its language names files.
std::optional<MoveRefusal> place_refusal(const analysis::extract::FileFacts& facts,
                                         std::string_view from, std::string_view to,
                                         const Layouts& layouts);

/// Adds to MovePlan::changes each Go file among `moves` whose `init` changes places with one of
/// another file of its package.
void tell_init_order(
    const indexer::IndexSnapshot& snap, const std::vector<PathMove>& moves,
    const std::function<const analysis::extract::FileFacts&(std::uint32_t file)>& facts,
    MovePlan& plan);

/// A file as its text is searched.
struct SearchedFile {
    std::string_view path;
    std::string_view text;
    const analysis::extract::FileFacts* facts = nullptr; // null for a config document
};

/// Adds the lines of `file`, which moves, with a string that names something by its old place.
/// False: the time was up.
bool find_own_paths(const Layouts& layouts, const std::filesystem::path& root,
                    const SearchedFile& file, const std::function<bool()>& expired,
                    std::vector<PathMention>& out);

/// Fills in MovePlan::mentions, for the texts as they are before MovePlan::files are written.
/// `links`: those that lead after the move to what they lead to now.
void find_mentions(
    const indexer::IndexSnapshot& snap, const std::filesystem::path& root, const Layouts& layouts,
    const std::vector<WorkspaceLink>& links, const MoveRequest& request,
    const std::function<const analysis::extract::FileFacts&(std::uint32_t file)>& facts,
    const std::function<bool()>& expired, MovePlan& plan);

/// Adds those of `links` to them that lead to what moves. git keeps such a link as it is.
void tell_links(const std::vector<WorkspaceLink>& links, const MoveRequest& request,
                MovePlan& plan);

/// Whether the package whose `__init__.py` is `file` binds `name` to something of its own, which is
/// taken from there, and no module is looked for. Not where it takes the module of that name
/// itself: `from . import till` in app/__init__.py. Nor where it takes what is at `module` now, a
/// file that will be the module of that name: its import is written anew with the others.
bool package_gives(const Layouts& layouts, std::string_view file, std::string_view name,
                   std::string_view module = {});

/// Python's: a statement may name several files, and what it binds is what the code below it
/// says, so an edit is of the statement.
struct PythonEdit {
    std::vector<TextEdit> edits;
    /// The files of each statement that stands there after the move, in their order.
    std::vector<std::vector<std::string>> named;
    /// Set: it cannot be written, for this reason.
    std::string why;
};

class PythonUses;

/// `row` of `facts`, whose file has `text` and stands at `importer`, then at `after`; `uses` are
/// of that text.
PythonEdit python_edit(const analysis::extract::FileFacts& facts, std::uint32_t row,
                       std::string_view text, std::string_view importer, std::string_view after,
                       const Layouts& layouts, PythonUses& uses);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_SPELLING_HPP
