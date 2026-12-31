// Which files an import names, by the paths of the workspace's files and its config documents
// alone: as they are, or as they would be once some of them have moved. The rules are the
// resolver's own, so what is said here of a workspace that is not there yet is what the index
// says once it is.
//
// For the languages whose imports name files. One that names a package, a crate or a type
// (Java, Go, Rust, C#, Swift, Elixir) is resolved by what the files declare, which is not here.
#ifndef ULSP_ANALYSIS_RESOLVE_IMPORT_FILES_HPP
#define ULSP_ANALYSIS_RESOLVE_IMPORT_FILES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/project_config.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

/// An import as it is written, or as it might be.
struct ImportText {
    /// Whose rules read it: a component's `<script>` is TypeScript.
    std::string_view language;
    /// The file it stands in, workspace-relative.
    std::string_view importer;
    std::string_view spec;
    /// taken_names() of the statement.
    std::span<const std::string_view> taken;
    /// C/C++: `#include <...>`.
    bool angled = false;
    /// is_relative() of the statement.
    bool relative = false;
    /// Of the file it stands in.
    const extract::FileFacts* facts = nullptr;
};

/// What an import names.
struct NamedFiles {
    /// Sorted; empty: none that is here.
    std::vector<std::string> files;
    /// None of `files` is proven, one alone neither: it may be another of them, or something that
    /// is not here. The `json` of a json.py beside the file may be Python's own, and of a
    /// colors.scss and a _colors.scss Sass takes neither.
    bool perhaps = false;
};

/// The names import `row` takes, by which Python and PHP tell what it names: each of
/// `from app import store, till` may be a file.
std::vector<std::string_view> taken_names(const extract::FileFacts& facts, std::uint32_t row);

/// Whether import `row` is C's `#include <...>`.
bool is_angled(const extract::FileFacts& facts, std::uint32_t row);

/// Whether import `row` is a path from its file's own directory and from no root, though it does
/// not begin with a dot: Ruby's `require_relative`.
bool is_relative(const extract::FileFacts& facts, std::uint32_t row);

/// Whether `module` is one of Python's own library (`time`), which an import of that name means
/// wherever it is found first.
bool of_pythons_library(std::string_view module);

/// Whether `<spec>` is a header that the system has, by its name.
bool of_the_system(std::string_view spec);

class ImportFiles {
public:
    /// `languages` outlives it.
    ImportFiles(const parse::LanguageRegistry& languages, const ProjectConfig& config);
    ~ImportFiles();
    ImportFiles(const ImportFiles&) = delete;
    ImportFiles& operator=(const ImportFiles&) = delete;
    ImportFiles(ImportFiles&&) = delete;
    ImportFiles& operator=(ImportFiles&&) = delete;

    void add(std::string_view path);
    bool has(std::string_view path) const;
    /// Has the file at `path`, which is here, say where constants are autoloaded from
    /// (FactsSummary::sets_autoload).
    void read_autoload(std::string_view path, const extract::FileFacts& facts);

    NamedFiles named(const ImportText& text) const;

    /// The definition that is found by the path of its file, which nothing has to import: the class
    /// that composer.json's PSR-4 rules or Ruby's Zeitwerk load from `path`. `facts` are of the
    /// file, which is here. Empty: there is none, and the file may be called anything.
    std::string found_by_path(std::string_view path, const extract::FileFacts& facts) const;

private:
    std::unique_ptr<Workspace> ws_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_IMPORT_FILES_HPP
