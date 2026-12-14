// Workspace-wide index of the C++ names that are no definition rows (using
// declarations, namespace aliases, hidden names, macros), by name: the
// counterpart of QualifiedNames for FileFacts::cpp.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

class FileSet;
struct FileRecord;

/// The owner of each C++ statement of one file: the qualified name of the
/// innermost namespace or class around it, "" at file scope. Row-parallel to
/// the tables of FileFacts.
struct CppOwners {
    std::vector<Sid> directives;
    std::vector<Sid> aliases;
    std::vector<Sid> usings;
    std::vector<Sid> hidden;
};

CppOwners cpp_owners(StringPool& strings, const extract::FileFacts& facts);

struct CppName {
    enum class Kind : std::uint8_t {
        alias,
        /// `using a::f;`, under `f`.
        using_name,
        /// `using enum a::E;`, under `E`.
        using_enum,
        hidden,
        macro,
    };

    FileId file = 0;
    /// The row in the kind's table.
    std::uint32_t row = 0;
    Kind kind = Kind::hidden;
    Sid owner = 0;

    friend auto operator<=>(const CppName&, const CppName&) = default;
};

class CppNames {
public:
    void add(StringPool& strings, FileId file, const FileRecord& record);
    void remove(StringPool& strings, FileId file, const FileRecord& record);

    std::span<const CppName> by_name(Sid name) const;

private:
    FlatMap<Sid, std::vector<CppName>> names_;
};

/// Every (name, entry) a file contributes, sorted, its rows left out: two
/// versions of a file that differ here changed what one of the names means.
std::vector<std::pair<Sid, CppName>> cpp_name_set(StringPool& strings, const FileRecord& record);

/// What of a C/C++ file reaches every file that includes it whatever names
/// they use: its includes, using statements, aliases, inline namespaces and
/// `#if` regions, each with the definitions it comes after. A file whose
/// signature changed has every transitive includer resolved again. An include no
/// file of `files` is called is left out (`<optional>`): nothing is behind it,
/// and such a file arriving later re-resolves its includers itself.
std::uint64_t include_signature(const StringPool& strings, const FileRecord& record,
                                const FileSet& files);

/// The last segment of a `::` path.
std::string_view cpp_last(std::string_view path);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP
