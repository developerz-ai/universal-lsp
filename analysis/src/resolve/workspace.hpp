// What the resolution of a whole project shares: the files, their records,
// the names they define, and what one resolve() batch caches over them.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/project_config.hpp"
#include "cpp_names.hpp"
#include "file_set.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"
#include "rust_paths.hpp"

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
    explicit Workspace(std::string root) : config(std::move(root)), rust(*this) {}

    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace&&) = delete;
    ~Workspace() = default;

    StringPool strings;
    FileSet files;
    /// The languages this workspace was indexed with. Null: the process-wide
    /// builtin registry. Set at the resolver seam, before any file is added.
    const parse::LanguageRegistry* registry = nullptr;
    ProjectConfig config;
    std::vector<FileRecord> records;
    QualifiedNames names;
    CppNames cpp_names;
    ReverseNames reverse;
    std::uint64_t candidates_examined = 0;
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
    /// Base references being resolved (file << 32 | reference), one inside
    /// another: naming a base can search a class scope, and searching a class
    /// scope names its bases. Meeting one again is a cycle, with no answer
    /// (Lookup::proven_base). Innermost last.
    std::vector<std::uint64_t> bases_open;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WORKSPACE_HPP
