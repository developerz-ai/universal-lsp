// What the resolution of a whole project shares: the files, their records,
// the names they define, and what one resolve() batch caches over them.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/project_config.hpp"
#include "autoload.hpp"
#include "cargo_crates.hpp"
#include "cpp_names.hpp"
#include "csharp_projects.hpp"
#include "file_set.hpp"
#include "member_writes.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"
#include "rust_paths.hpp"
#include "work_count.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct CppUnit;
class CppFunctions;

struct Workspace {
    Workspace(const parse::LanguageRegistry& registry, std::string root)
        : languages(registry), config(std::move(root)), autoload(files), cargo(files), rust(*this) {
    }

    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace&&) = delete;
    ~Workspace() = default;

    /// The workspace's languages: a file's rules and import resolvers by its id.
    const parse::LanguageRegistry& languages;
    StringPool strings;
    FileSet files;
    ProjectConfig config;
    /// Where Ruby constants are found that nothing requires.
    Autoload autoload;
    /// C# compilation projects: what a global using's scope is.
    CSharpProjects csharp;
    /// The crates of the workspace, and what each one's code may name.
    CargoCrates cargo;
    std::vector<FileRecord> records;
    QualifiedNames names;
    CppNames cpp_names;
    MemberWrites member_writes;
    ReverseNames reverse;
    WorkCount candidates_examined;
    /// References resolved through a Tier 3 receiver type (cumulative).
    std::uint64_t typed_receivers = 0;
    /// (file << 32 | import) -> the targets of a re-export statement. Valid
    /// for one Resolver::resolve() batch: no facts or config change inside one.
    FlatMap<std::uint64_t, std::vector<FileId>> reexport_targets;

    /// A name looked up through re-exports from a set of files: every
    /// definition reached, and the re-export statements that named no file
    /// (one appearing later can change the answer).
    struct ExportWalk {
        std::vector<SymRef> defs;
        std::vector<std::uint64_t> missing; // file << 32 | import
        std::vector<Sid> names;             // asked for under, where one was renamed
        std::vector<FileId> modules;        // `export * as ns from`: what `ns` is, whole
        bool guessed = false;               // through a `default` taken for its name
    };

    /// (files, name) -> its walk, for the same batch.
    std::map<std::pair<std::vector<FileId>, Sid>, ExportWalk> export_walks;
    /// Where Rust paths lead, for the state of the files since the last change.
    RustPaths rust;
    /// Root file -> its C/C++ translation unit, for the same batch.
    FlatMap<FileId, std::shared_ptr<CppUnit>> cpp_units;
    /// Qualified name -> the C/C++ functions its rows are, for the same batch.
    FlatMap<Sid, std::shared_ptr<CppFunctions>> cpp_functions;
    /// Nothing but the global namespace is called `std`, for the same batch;
    /// empty until asked.
    std::optional<bool> cpp_one_std;

    /// Whether C++ has a namespace called so, and whether anything else.
    struct CppCalled {
        bool space = false;
        bool other = false;
    };

    /// For the same batch.
    FlatMap<Sid, CppCalled> cpp_called;
    /// Base references being resolved (file << 32 | reference), one inside
    /// another: naming a base can search a class scope, and searching a class
    /// scope names its bases. Meeting one again is a cycle, with no answer
    /// (Lookup::proven_base). Innermost last.
    std::vector<std::uint64_t> bases_open;
    /// Cycles met, and walks cut short: an answer worked out meanwhile may be of its place alone.
    std::uint64_t base_cycles = 0;
    /// The file whose references are being resolved, whichever file's scope is asked in.
    FileId asking = kNoFile;
    /// The file whose text spells the member being looked up, in whose language it is meant:
    /// `asking`, or one whose own text says what a definition of it holds (Lookup::type_of).
    FileId speaker = kNoFile;
    /// Classes being asked for a member, one inside another (OpenClass).
    int classes_open = 0;
    /// What each base reference was proven to name, in Java by the depth of the member lookup
    /// that asked: for one file's references, which depend on all the names it took.
    std::map<std::pair<std::uint64_t, int>, std::optional<SymRef>> bases_proven;

    /// C#, for the same batch: (file << 32 | namespace) -> whether a global using of it
    /// holds in the file; (file << 32 | declaring file) -> whether the file's
    /// compilations see what is declared there, public or of its own assembly only.
    struct CSharpAnswers {
        FlatMap<std::uint64_t, Tri> scope;
        FlatMap<std::uint64_t, Tri> sees;
        FlatMap<std::uint64_t, Tri> sees_internal;
    };

    CSharpAnswers csharp_answers;

    /// (file, member) -> whether another may write it, for the same batch.
    WrittenAnswers written_answers;

    /// Forgets all that is for one batch.
    void clear_answers() {
        written_answers.clear();
        reexport_targets.clear();
        export_walks.clear();
        rust.clear();
        cpp_units.clear();
        cpp_functions.clear();
        cpp_one_std.reset();
        cpp_called.clear();
        bases_proven.clear();
        csharp_answers = {};
        autoload.clear_answers();
    }
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
