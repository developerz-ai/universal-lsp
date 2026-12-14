// The workspace-wide name tables: simple name -> definitions and qualified
// name -> definitions, across every live file. Per-module export tables live
// on the FileRecord; these are the "globally unique name" and "qualified
// path" steps of lookup.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP

#include "file_record.hpp"

#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

struct NameEntry {
    SymRef ref;
    extract::DefKind kind = extract::DefKind::function;
    Sid family = 0;
    /// Not nested in a function or method: visible beyond its own body.
    bool global = false;
    /// Internal linkage (Visibility::file, e.g. C++ `static`): no other
    /// translation unit's lookup lands on it. Set for headers too: a header's
    /// internal-linkage def belongs to each TU that includes it, not to the
    /// whole workspace.
    bool file_local = false;
    /// `file_local` declared in a header: reachable only through the caller's
    /// include closure (the header is part of that TU). False for internal
    /// linkage in a source file, which no other file may see.
    bool file_local_in_header = false;
};

class QualifiedNames {
public:
    void add(FileId file, const FileRecord& record);
    void remove(FileId file, const FileRecord& record);

    std::span<const NameEntry> by_name(Sid name) const;
    std::span<const NameEntry> by_qname(Sid qname) const;
    std::span<const FileId> in_package(Sid package) const;

private:
    FlatMap<Sid, std::vector<NameEntry>> names_;
    FlatMap<Sid, std::vector<NameEntry>> qnames_;
    FlatMap<Sid, std::vector<FileId>> packages_;
};

/// Whether `def` is nested in a function or method body.
bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
