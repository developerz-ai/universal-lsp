// What the resolution of a whole project shares: the files, their records,
// the names they define, and what one resolve() batch caches over them.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/jvm_source_roots.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/resolve/python_bound.hpp"
#include "analysis/resolve/saved.hpp"
#include "autoload.hpp"
#include "cargo_crates.hpp"
#include "cpp_names.hpp"
#include "csharp_projects.hpp"
#include "edited_files.hpp"
#include "file_records.hpp"
#include "file_set.hpp"
#include "go_modules.hpp"
#include "member_writes.hpp"
#include "provided_as.hpp"
#include "python_name.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"
#include "ruby_built_on.hpp"
#include "rust_macro_blocks.hpp"
#include "rust_paths.hpp"
#include "walk_key.hpp"
#include "work_count.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct CppUnit;
class CppFunctions;

struct Workspace {
    Workspace(const parse::LanguageRegistry& registry, std::string root)
        : languages(registry), config(std::move(root)), autoload(files), cargo(files),
          records(*this), names(strings, registry), reverse(strings), rust(*this) {}

    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace&&) = delete;
    ~Workspace() = default;

    /// Starts out as `workspace`, which stays as it is and outlives this. Of a file of it
    /// nothing is read before somebody asks for the file, for a name or a package it has or for a
    /// file it waits for. One that adds to the tables below what none of these leads to says so
    /// (Saved::found_by_no_name), and is read at once.
    void attach(std::shared_ptr<const Saved> workspace);

    /// A saved file's part in the tables below that are not by the names of its definitions
    /// (`names`): in them from now on.
    void join(FileId file);
    /// The same for every saved file that may write or inherit something called `name`:
    /// before member_writes is asked for it.
    void join_those_with(Sid name);
    /// One of them, the next; nullopt when all are in.
    std::optional<FileId> join_one_with(Sid name);

    // What `names` has of files that no name of a definition leads to, each file that may have
    // some of it joined first. Good until a file changes.

    /// The references that include or inherit something called `name`, by the files of `family`.
    std::span<const Inclusion> included(Sid family, Sid name);
    /// The bases of what is called `name`, in all its bodies (FileRecord::mixed_into).
    std::span<const Inclusion> mixed_into(Sid name);
    /// The functions of a family's files whose result a framework hands on under `name`
    /// (`@provider`); under kEverywhere, those it hands to every test.
    std::span<const SymRef> providers(Sid family, Sid name);
    /// The files that say they are in `package`, of the languages that ask for one.
    std::span<const FileId> in_package(Sid package);
    /// The files whose class is called `name` (FileRecord::file_class).
    std::span<const FileId> file_class(Sid name);

    /// FileRecord::language of a live file, which is not read for it.
    std::string_view language(FileId file) const;

    /// NameEntry::file_local.
    bool file_local(const NameEntry& e) {
        return e.file_local == Tri::maybe
                   ? records[e.ref.file].surface().defs.visibility[e.ref.def] ==
                         extract::Visibility::file
                   : e.file_local == Tri::yes;
    }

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
    /// The Go modules of the workspace: where an import path leads.
    GoModules go;
    /// Null: every file there is was given here.
    std::shared_ptr<const Saved> saved;
    FileRecords records;
    QualifiedNames names;
    CppNames cpp_names;
    MemberWrites member_writes;
    ReverseNames reverse;
    /// By saved file: its part is in the tables (join()).
    std::vector<bool> joined;
    /// By file: the others with a keyword label of a parameter there. `Till(limit=3)` has an edge
    /// to the class alone, and its label names one of the constructor's: no edge says who reads
    /// that.
    FlatMap<FileId, FlatSet<FileId>> labelled;

    /// Which saved files are joined when, beside those that were at the start.
    struct Joins {
        /// Those that may inherit, include or write what somebody asks for by its name, and by
        /// that name, the first of them not looked at.
        std::vector<FileId> under_names;
        FlatMap<Sid, std::uint32_t> looked_to;
        /// Those whose functions a framework hands to others.
        std::vector<FileId> providing;
        FlatMap<std::uint32_t, std::vector<FileId>> of_package; // package_key()
        StringMap<std::vector<FileId>> of_class;                // file_class() of the path
    };

    Joins joins;
    WorkCount candidates_examined;
    EditedFiles edited;
    /// References resolved through a Tier 3 receiver type (cumulative).
    std::uint64_t typed_receivers = 0;
    /// The members that the reference being resolved passed over for the side they are of.
    std::vector<SymRef> other_side;
    /// The members that it passed over for a base that is not here and may have them first.
    std::vector<SymRef> behind;
    /// (file << 32 | import) -> the targets of a re-export statement. Valid
    /// for one Resolver::resolve() batch: no facts or config change inside one.
    FlatMap<std::uint64_t, std::vector<FileId>> reexport_targets;

    /// A name looked up through re-exports from a set of files: every
    /// definition reached.
    struct ExportWalk {
        std::vector<SymRef> defs;
        std::vector<Sid> names;      // asked for under, where one was renamed
        std::vector<FileId> modules; // `export * as ns from`: what `ns` is, each once
        std::vector<FileId> made;    // whose default that is, FileRecord::made, each once
        /// Through a `default` taken for its name, or where a Python module that is not here may
        /// have it.
        bool guessed = false;
        // Python: modules that are read in a circle. It depends on what each one there runs, and
        // is asked again and again (python_circle).
        std::vector<FileId> circles;
        // Python, of PythonBound.
        bool several = false; // definitions of one or the other, whatever a use can mean of them
        std::uint32_t folders = 0;
        bool sure = false;
        bool valued = false; // of what no definition here says a file here gives the value
        bool handed = false; // PythonBound::valued: not the file that asks alone
        bool given = false;  // the one that asks, and there is nothing else to guess at

        /// The name is one module and nothing else. Of two `export *` that each have another by
        /// it, or a value, it is neither.
        bool one_module() const {
            return modules.size() + folders == 1 && defs.empty() && !guessed;
        }

        /// In Python, one definition or one module. `lacks`: the values that the file itself gives
        /// the name (`given`) are known not to be meant.
        bool one(bool lacks = false) const {
            const auto places = modules.size() + folders;
            return (!guessed || (lacks && given)) &&
                   (defs.empty() ? places == 1 : !several && places == 0);
        }

        /// In Python, what a module that is not here has, if anything.
        bool outside() const { return guessed && !valued && empty() && folders == 0; }

        /// Nothing here is known to have it.
        bool empty() const { return modules.empty() && defs.empty(); }

        /// In Python, nor may a module have it that is not here: read there it is a NameError.
        bool nothing() const { return empty() && folders == 0 && !guessed; }
    };

    /// (files, name, the place of a Python module that asks, else kNone) -> its walk, for the same
    /// batch. Of a name that a function imports the place is where the first such statement begins.
    std::unordered_map<WalkKey, ExportWalk, WalkHash, WalkEqual> export_walks;
    /// What Python modules say of the names that were asked for, for the same batch.
    PythonNameTable python_names;
    FlatMap<FileId, std::vector<Sid>> python_circles; // python_circle()
    /// Where Python imports lead, for the same batch.
    PythonModules::Known python;
    std::map<std::uint64_t, PythonClassBody> python_class_bodies; // python_class_body()
    /// The Python modules that may run more files than before, until the next batch, each with
    /// those that it ran (dependents_of_circles).
    std::vector<std::pair<FileId, std::vector<FileId>>> python_ran;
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
    /// One more for each file whose references were: what one consulted, the next has not.
    std::uint64_t turn = 0;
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
    /// compilations see what is declared there, public or of its own assembly only; the
    /// projects of each file, and how near two such groups are.
    struct CSharpAnswers {
        FlatMap<std::uint64_t, Tri> scope;
        FlatMap<std::uint64_t, Tri> sees;
        FlatMap<std::uint64_t, Tri> sees_internal;
        FlatMap<FileId, std::uint32_t> compiled_by;
        FlatMap<std::uint64_t, CSharpProjects::Kin> kin; // of what compiles them
    };

    CSharpAnswers csharp_answers;

    /// For the same batch.
    RubyBuiltOnNames ruby_built_on;
    RubyHeldNames ruby_held;
    RubyRebindingNames ruby_rebinding;
    ProvidedNames provided;
    FlatMap<FileId, std::uint32_t> platforms;                       // platforms_of its path
    FlatMap<FileId, std::shared_ptr<const RustOpaque>> rust_opaque; // Lookup::rust_macro_block

    /// ProjectConfig::one_project() of the two files, for the same batch.
    bool one_project(FileId file, FileId other) {
        const auto key = std::uint64_t{file} << 32U | other;
        const auto [at, fresh] = one_project_.try_emplace(key, file == other);
        if (fresh && file != other) {
            at->second = config.one_project(files.path(file), files.path(other));
        }
        return at->second;
    }

    /// (file, member) -> whether another may write it, for the same batch.
    WrittenAnswers written_answers;
    /// written_by_others() of `asking`, by the string's offset.
    FlatMap<std::uint32_t, WrittenBy> written_here;
    /// What was looked up since this was last cleared counts a WrittenBy::stranger for nobody: a
    /// type checker says the same, and who writes a name asks (FileRecord::trusted_refs).
    bool on_trust = false;

    /// jvm_source_roots of the file at `path`, whose names ask for them one after the other.
    std::shared_ptr<const JvmSourceRoots> jvm_roots(std::string_view path,
                                                    std::string_view language) {
        if (roots_of_ != path) {
            roots_ = std::make_shared<JvmSourceRoots>(jvm_source_roots(path, language, languages));
            roots_of_ = path;
        }
        return roots_;
    }

    /// Forgets all that was answered in one batch.
    void clear_answers() {
        written_answers.clear();
        written_here.clear();
        reexport_targets.clear();
        export_walks.clear();
        python_names.clear();
        python_circles.clear();
        python.clear();
        python_class_bodies.clear();
        rust.clear();
        cpp_units.clear();
        cpp_functions.clear();
        cpp_one_std.reset();
        cpp_called.clear();
        bases_proven.clear();
        csharp_answers = {};
        ruby_built_on.clear();
        ruby_held.clear();
        ruby_rebinding.clear();
        provided.clear();
        roots_of_.reset();
        one_project_.clear();
        platforms.clear();
        rust_opaque.clear();
        autoload.clear_answers();
    }

private:
    FlatMap<std::uint64_t, bool> one_project_;
    std::optional<std::string> roots_of_;
    std::shared_ptr<const JvmSourceRoots> roots_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
