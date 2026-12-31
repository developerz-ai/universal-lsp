// Workspace-wide index of the C and C++ names FileFacts::cpp has (using
// declarations, namespace aliases, hidden names, the lines that define macros),
// by name: the counterpart of QualifiedNames.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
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

    /// How the `#if` branches lie (CppFacts::conditionals): the one around each, or
    /// kNone, and the first one of its `#if`.
    std::vector<std::uint32_t> around;
    std::vector<std::uint32_t> chain;
    /// By row of Imports: whether one of them holds the `#include`.
    std::vector<bool> included_if;

    /// The same of any row: an `#include` may name a file of another language, which has none.
    bool in_branch(std::size_t import) const {
        return import < included_if.size() && included_if[import];
    }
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
        /// `template <> class Box<int> {`, under `Box`; its owner is `Box`
        /// with its namespace, its row the definition's. And the function
        /// `template <> void Box<int>::get() {`, under `get`, owner `Box::get`.
        specialization,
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

    /// All of them, by kind, then file, then owner, then row.
    std::span<const CppName> by_name(Sid name) const;

    // A binary search each: how many other files or classes have one called
    // that costs nothing.
    std::span<const CppName> by_name(Sid name, CppName::Kind kind) const;
    std::span<const CppName> by_name(Sid name, CppName::Kind kind, FileId file) const;
    std::span<const CppName> by_name(Sid name, CppName::Kind kind, FileId file, Sid owner) const;

private:
    FlatMap<Sid, std::vector<CppName>> names_;
};

/// A name, its entry, and for a hidden one its type and the `#if`s around it, for a
/// macro's line what it does and which of the name's lines it is.
using CppNameEntry = std::tuple<Sid, CppName, Sid>;

/// Every (name, entry) a file contributes, sorted, its rows left out: two
/// versions of a file that differ here changed what one of the names means.
std::vector<CppNameEntry> cpp_name_set(StringPool& strings, const FileRecord& record);

/// What of a C/C++ file reaches every file that includes it whatever names
/// they use: its includes, using statements, aliases, inline namespaces and
/// `#if` regions, each with the definitions it comes after. A file whose
/// signature changed has every transitive includer resolved again. An include no
/// file of `files` is called is left out (`<optional>`): nothing is behind it,
/// and such a file arriving later re-resolves its includers itself.
std::uint64_t include_signature(const StringPool& strings, const FileRecord& record,
                                const FileSet& files);

/// The includes that no file of `files` is called, sorted, each once, and "<>" for all that are the
/// system's: what include_signature() leaves out. While there is any, a name that a C file calls
/// and nothing declares may be declared in it (CppLookup::absent).
std::vector<std::string> includes_not_here(const FileRecord& record, const FileSet& files);

/// Whether a struct, union or enum tag names C's `def` (`struct node { ... }`), and
/// whether a bare name does (`node_t`). Of `typedef struct node { ... } node;`, one
/// definition (ADR 0025), both do.
struct CNames {
    bool tag;
    bool ordinary;
};

CNames c_names(const extract::FileFacts& facts, std::uint32_t def);

/// The struct typedef `def` defines beside itself: `shape`, the next row, of
/// `typedef struct shape { ... } shape_t;`.
std::optional<std::uint32_t> c_struct_in(const extract::FileFacts& facts, std::uint32_t def);

/// `class X { ... }`, not the forward declaration `class X;`.
inline bool cpp_has_body(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    if (defs.kind[def] == extract::DefKind::enum_) { // `enum class Kind : int;` has none
        return def + 1 < defs.size() && defs.parent[def + 1] == def;
    }
    return defs.range[def].bytes.end > defs.name_range[def].bytes.end;
}

/// The last segment of a `::` path.
std::string_view cpp_last(std::string_view path);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMES_HPP
