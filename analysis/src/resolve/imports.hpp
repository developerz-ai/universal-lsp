// P1 import resolution: an import spec as written -> the workspace files it
// names. Families with project semantics (tsconfig paths, Python packages,
// Rust crates, Go modules, Java packages, C include dirs, PHP namespaces by
// composer.json PSR-4) resolve natively;
// every other language by its plugin's `imports.resolvers` table. Either way a
// fixed rule set over the file set and the project's build files
// (project_config) — never a guess across the whole workspace. A spec that
// names nothing in the workspace is `external` (std, node_modules, crates.io):
// not an error, not parked.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/resolve/family.hpp"
#include "analysis/resolve/project_config.hpp"
#include "csharp_projects.hpp"
#include "file_set.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {
struct FileFacts;
} // namespace ulsp::analysis::extract

namespace ulsp::analysis::resolve {

enum class BaseRow : std::uint32_t;
struct FileRecord;
struct Outcome;
struct Workspace;

/// `module` is a name of Python's own library, the modules that 3.12 to 3.14 dropped among them.
bool of_the_library(std::string_view module);

struct ImportRequest {
    std::string_view language;
    std::string_view importer;
    std::string_view spec;
    /// The names the statement binds (`from . import a, b`): Python binds
    /// submodules this way, so they can be files themselves.
    std::span<const std::string_view> bound;
    /// C/C++: `#include <...>`.
    bool angled = false;
    /// extract::Imports::kRelative: the plugin's resolvers of kind `relative` alone.
    bool relative = false;
    /// Python: the importer's facts, of which another import may say what this one is not.
    const extract::FileFacts* facts = nullptr;
    /// Gets the stem of every path a plugin callback named, whether a file is
    /// there or not: one appearing or leaving there changes the answer, and no
    /// stem of the spec says so. Of Python `__init__`, where one decides. Null: nobody watches.
    std::vector<std::string>* named_stems = nullptr;
};

ImportResolution resolve_import(const ImportRequest& request, Workspace& ws);

/// What import statement `i` of the file `record` at `path` resolves to; `named_stems`
/// as in ImportRequest.
ImportResolution resolve_statement(Workspace& ws, const FileRecord& record, std::string_view path,
                                   std::uint32_t i, std::vector<std::string>* named_stems);

/// Every path segment of a spec: a file whose stem or directory name is one
/// of them may change what the spec resolves to when it appears or vanishes.
std::vector<std::string> import_stems(std::string_view spec);

/// Stems of files a spec depends on without spelling them: a crate's root, the directory a Go
/// module is in, the files that a tsconfig or a package.json says for a module of JavaScript.
std::vector<std::string> entry_stems(std::string_view language, std::string_view importer,
                                     std::string_view spec, const Workspace& ws);

/// The first of import_stems() that an import of `path` has for its name: `till` of
/// `src/till.service.ts`, which is imported as `./till.service`.
std::string_view first_stem(std::string_view path);

/// The names `path` can satisfy in import_stems(): its stem and its directory's name, the
/// first_stem() of both, its modules. Whoever imports it waits for one of them
/// (DefinitionReaders::find_importers).
std::vector<std::string_view> file_stems(std::string_view path, const FileSet& files);

struct Workspace;

/// Rebuilds the per-import lookup tables from rec.imports.
void index_imports(Workspace& ws, FileRecord& rec);

class FactsSource;

/// A file that says where a SwiftPM package starts.
bool is_swift_manifest(std::string_view path);

/// The targets `path` can be in, by its directories alone: where packages
/// start decides which one it is.
std::vector<std::string_view> swift_target_names(std::string_view path);

/// Those, and the ones that a manifest declares the directory of `path` for.
std::vector<std::string_view> swift_modules(std::string_view path, const FileSet& files);

/// The targets that the manifest at `path`, of `facts`, gives a directory of their own, or some
/// files of it.
std::vector<SwiftTarget> swift_declared_targets(const extract::FileFacts& facts,
                                                std::string_view path);

/// Where the Swift file at `path` is; FileSet::swift_home keeps it for the files of the workspace.
SwiftHome swift_home_of(std::string_view path, const FileSet& files);

namespace detail {
ImportResolution resolve_swift(const ImportRequest& r, FileSet& files);
ImportResolution resolve_js(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config);
ImportResolution resolve_go(const ImportRequest& r, Workspace& ws);
ImportResolution resolve_python(const ImportRequest& r, const FileSet& files);
/// `sys/types.h`, `string.h`: headers the system has, so the compiler reads
/// those, whatever copy the workspace keeps. It has none called `net/lobby.hpp`.
bool system_header(std::string_view spec);
/// Appends the file at `path` to `out` when it exists and is not there yet.
void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out);
std::vector<SymRef> csharp_alias_declarations(Workspace& ws, const FileRecord& importer,
                                              std::uint32_t row, Sid name);
/// An import of `file` gives the first name of `path` a meaning in `enclosing`: `using A = B;`, of
/// `A.Desk`. In C# not one of another namespace's body. Another file that reads the path there
/// waits for one.
bool bound_by_import(Workspace& ws, FileId file, std::string_view path, std::uint32_t enclosing,
                     FlatSet<Sid>& consulted);
/// `using Acme.Shapes;`: the files declaring in that namespace.
ImportResolution resolve_csharp_namespace(Workspace& ws, const FileRecord& importer,
                                          std::uint32_t row, FlatSet<Sid>* consulted = nullptr);
/// `def`, this file's, is declared outside the namespace block holding
/// `enclosing`: the block's namespace (in every file), its usings and aliases
/// come first, so csharp_visible_type decides, not the lexical scope.
bool csharp_outside_namespace(const extract::FileFacts& facts, std::uint32_t def,
                              std::uint32_t enclosing);
/// Swift: the classes that base `row` of `file`, which is in no module and has nothing that proves
/// one, most likely names. None in a module, where the files of it have that or nobody.
std::vector<SymRef> swift_likely_bases(Workspace& ws, FileId file, BaseRow row,
                                       FlatSet<Sid>& consulted);
/// Parts of type `def` may stand in other files: Swift's extensions, C#'s where it says `partial`.
bool in_parts(const FileRecord& r, std::uint32_t def);
/// Types `a` and `b` are parts of one: both say `partial`, have one name and the
/// same type parameters, and one project may compile both. Whoever asks notes the name.
bool parts_of_one(Workspace& ws, SymRef a, SymRef b);
/// C#: `member` is of a class with the qualified name of `cls`, and that is another one, `Till<K,
/// V>` beside `Till<T>`.
bool of_another_class(Workspace& ws, SymRef cls, SymRef member, FlatSet<Sid>& consulted);
/// C#: `found` are members of a `Till` of `file` and of one elsewhere, and that file has a
/// `Till<T>` as well. No fact says how many types the name is given, so the nearer one hides
/// nothing: each of `found` may be meant. Drops those of a project that is not referenced.
bool csharp_either(Workspace& ws, FileId file, std::vector<SymRef>& found, FlatSet<Sid>& consulted);
/// How near the project of `other` is to that of `file`, cached per batch.
CSharpProjects::Kin csharp_kin(Workspace& ws, FileId file, FileId other);
/// `def` is in no namespace.
bool csharp_global(const extract::FileFacts& facts, std::uint32_t def);
/// Of what a name of `file` may mean in one scope, leaves what the nearest projects declare.
/// Another project's global namespace is seen by a reference alone: its name says nothing, as
/// a namespace's does. False: none is known to lead to what is left, and none to be missing.
bool csharp_nearest(Workspace& ws, FileId file, std::vector<SymRef>& found);
/// A type by its short name: each enclosing namespace outward, its own types
/// first, then those of the namespaces its using-directives name. `before`: only those
/// nearer than what is written in that namespace ("": outside of every one). `heir`: the class
/// that is built on the type, and so is none of its parts; then of every scope, for no fact says
/// how many types a base is given.
Outcome csharp_visible_type(Workspace& ws, FileId file, std::string_view name,
                            extract::RefContext context, std::uint32_t enclosing,
                            std::optional<std::string_view> before = std::nullopt,
                            std::optional<SymRef> heir = std::nullopt);
ImportResolution resolve_csharp_alias(Workspace& ws, const FileRecord& importer, std::uint32_t row);
ImportResolution resolve_jvm(const ImportRequest& r, Workspace& ws);
/// `alias Shop.Repo`: the files defining the module.
ImportResolution resolve_elixir(const ImportRequest& r, Workspace& ws);
void watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                  ImportResolution& imp, FlatSet<Sid>& consulted);
/// How the spec of PHP's `use function A\\f` starts, and that of `use const A\\F`.
inline constexpr std::string_view kPhpFunction = "function ";
inline constexpr std::string_view kPhpConst = "const ";

/// The kind of name a PHP `use` binds: a function, a constant and a class can share one.
inline std::string_view php_use_kind(std::string_view spec) {
    return spec.starts_with(kPhpFunction) ? kPhpFunction
           : spec.starts_with(kPhpConst)  ? kPhpConst
                                          : std::string_view{};
}

/// The kind a bare name in `context` has.
inline std::string_view php_use_kind(extract::RefContext context) {
    return context == extract::RefContext::call   ? kPhpFunction
           : context == extract::RefContext::read ? kPhpConst
                                                  : std::string_view{};
}

/// PHP's `\\App\\Text\\f` or `App\\Text\\f` as the qualified name of its declaration.
inline std::string_view php_qualified(std::string_view name) {
    name.remove_prefix(name.starts_with('\\') ? 1 : 0);
    return name;
}

/// PHP `use A\\B\\C`: the file composer.json's PSR-4 rules load it from, else those
/// that declare it: its whole name is one in the program. `use function A\\f`, `use const
/// A\\F`: those that declare it. A `require` path is the plugin's.
ImportResolution resolve_php_use(const ImportRequest& r, Workspace& ws);
ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config);
/// Of `found`, what the plugin's table has for a Sass module, the one that Sass takes, or what the
/// table cannot say: the partial `_colors.scss`, and a directory's index.scss.
ImportResolution or_partial(ImportResolution found, const ImportRequest& r, const FileSet& files);
} // namespace detail

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
