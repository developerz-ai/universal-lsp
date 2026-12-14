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
    /// Internal linkage (Visibility::file): no other file's lookup lands on it.
    bool file_local = false;
};

class QualifiedNames {
public:
    void add(FileId file, const FileRecord& record);
    void remove(FileId file, const FileRecord& record);

    std::span<const NameEntry> by_name(Sid name) const;
    std::span<const NameEntry> by_qname(Sid qname) const;
    std::span<const FileId> in_package(Sid package) const;
    /// The Ruby references (`SymRef::def` is a reference row) that include or
    /// inherit something called `name`.
    std::span<const SymRef> included(Sid name) const;
    /// `qname` names a namespace and no class.
    bool is_namespace(Sid qname) const;

private:
    FlatMap<Sid, std::vector<NameEntry>> names_;
    FlatMap<Sid, std::vector<NameEntry>> qnames_;
    FlatMap<Sid, std::vector<FileId>> packages_;
    FlatMap<Sid, std::vector<SymRef>> included_;
};

/// Whether `def` is nested in a function or method body.
bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
