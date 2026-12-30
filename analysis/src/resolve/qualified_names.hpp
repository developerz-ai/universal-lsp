// The workspace-wide name tables: simple name -> definitions and qualified
// name -> definitions, across every live file. Per-module export tables live
// on the FileRecord; these are the "globally unique name" and "qualified
// path" steps of lookup.
//
// Of a saved workspace (Saved), a name's definitions come in when the name is first asked for
// or a file that has one changes; from then on what is here is all there is of it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/saved.hpp"
#include "file_record.hpp"
#include "table_reads.hpp"
#include "tri.hpp"

#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;
class FileRecords;

struct NameEntry {
    SymRef ref;
    extract::DefKind kind = extract::DefKind::function;
    /// Not nested in a function or method: visible beyond its own body.
    bool global = false;
    /// Internal linkage (Visibility::file): no other file's lookup lands on it. Of a saved
    /// file maybe: its record says it (Workspace::file_local).
    Tri file_local = Tri::no;
    /// Its file has code snippets, or may have: what language it is of, that file says
    /// (language_at).
    bool among_snippets = false;
    Sid family = 0;
};

/// The definitions under one name, in the order they were added. Most names
/// have one — nearly every qualified name does — and it is held in the table
/// itself: a vector per name paid a heap block for each (6.5 MB live on
/// django, a third of it those blocks).
class NameEntries {
public:
    explicit NameEntries(const NameEntry& first) : one_(first) {}

    void add(const NameEntry& entry);
    /// Drops `file`'s entries. True when none is left: the caller drops the name.
    bool erase_file(FileId file);

    /// Valid until the table that holds this changes.
    std::span<const NameEntry> entries() const noexcept {
        return more_ ? std::span<const NameEntry>(*more_) : std::span<const NameEntry>(&one_, 1);
    }

private:
    NameEntry one_;
    /// Every entry, once there are two.
    std::unique_ptr<std::vector<NameEntry>> more_;
};

static_assert(sizeof(NameEntry) == 16 && sizeof(NameEntries) == 24,
              "one table slot per name, no padding: these are the resolver's largest tables");

/// Extensions of one name and family (modifier::receiver), by the last name of the class their
/// receiver names (Defs::receiver: `fun C.m()`, `this C c`: `C`; through `import p.C
/// as A` or `using A = p.C;`, `A` too); `any`: those no one name narrows (`fun <T>
/// Box<T>.m()`, `this T t`, one written in a Kotlin class).
struct Extensions {
    FlatMap<Sid, std::vector<SymRef>> by_receiver;
    std::vector<SymRef> any;
    /// Those of saved files, whose receivers nobody has read yet: none in what
    /// QualifiedNames::extensions gives.
    std::vector<SymRef> unread;
};

/// A Ruby or Python reference that includes or inherits a module or class.
struct Inclusion {
    FileId file = 0;
    BaseRow base{};
};

class QualifiedNames {
public:
    /// `strings` interns the receiver names of extensions, `languages` says which families there
    /// are.
    QualifiedNames(StringPool& strings, const parse::LanguageRegistry& languages)
        : strings_(strings), languages_(languages) {}

    /// Has the definitions of `saved`'s files too, each under its two names. It outlives this.
    void attach(const Saved& saved);

    void add(FileId file, const FileRecord& record);
    /// What is here of the file beside its definitions by their own names: all that the names of a
    /// saved file's definitions do not bring in.
    void add_beside(FileId file, const FileRecord& record);
    void remove(FileId file, const FileRecord& record);

    // What these give is good until a file is added or removed.
    std::span<const NameEntry> by_name(Sid name);
    std::span<const NameEntry> by_qname(Sid qname);
    /// Two languages of `family` have files here, and share their packages.
    bool mixed(Sid family) const;
    /// The constants called `name` of a family's files, not in a body: what a
    /// case label may read, without a row of another language's.
    std::span<const SymRef> global_constants(Sid family, Sid name);
    /// The extensions called `name` of a family's files, or null. `records`: those files'.
    const Extensions* extensions(Sid family, Sid name, FileRecords& records);
    /// The methods called `name` that interfaces of a family's files ask for: Go's, whose
    /// types name no interface they implement.
    std::span<const SymRef> interface_methods(Sid family, Sid name);
    /// `qname` names a namespace and no class.
    bool is_namespace(Sid qname);
    /// The files of `family` with a project-wide import of `spec` (C# `global using`),
    /// once per such import.
    std::span<const FileId> project_usings(Sid family, Sid spec);

    /// Which of these names the file that is being resolved has read.
    TableReads reads;

private:
    /// Has these, of all the files there are: a saved one is asked for first.
    friend struct Workspace;
    std::span<const FileId> in_package(Sid package) const;
    std::span<const FileId> file_class(Sid name) const;
    std::span<const Inclusion> included(Sid family, Sid name) const;
    std::span<const Inclusion> mixed_into(Sid name) const;
    std::span<const SymRef> providers(Sid family, Sid name) const;

    /// An entry stays where it is while others come in: one name is asked for in the middle of
    /// another's entries.
    using Names = ankerl::unordered_dense::segmented_map<Sid, NameEntries>;

    /// Brings in the saved definitions of a name, once.
    void bring_name(Sid name);
    void bring_qname(Sid qname);
    NameEntry saved_entry(const Saved::Def& def);
    /// The extensions of a file (extension_names.cpp), their names brought in already.
    void add_extensions(FileId file, const FileRecord& record);
    void erase_extensions(FileId file, const FileRecord& record);
    /// How many files there are of a language that has packages.
    std::uint32_t& sharing(Sid family, const std::string& language);

    static std::uint64_t family_key(Sid family, Sid name) {
        return (std::uint64_t{family} << 32U) | name;
    }

    StringPool& strings_;
    const parse::LanguageRegistry& languages_;
    const Saved* saved_ = nullptr;
    FlatSet<Sid> brought_names_;
    FlatSet<Sid> brought_qnames_;
    Names names_;
    Names qnames_;
    FlatMap<Sid, std::vector<FileId>> packages_;
    FlatMap<Sid, std::vector<FileId>> file_classes_;
    /// Family -> its languages that have packages, and how many files are of each.
    FlatMap<Sid, std::map<std::string, std::uint32_t>> sharing_;
    FlatMap<std::uint64_t, std::vector<SymRef>> constants_;         // family << 32 | name
    FlatMap<std::uint64_t, std::vector<SymRef>> interface_methods_; // family << 32 | name
    FlatMap<std::uint64_t, std::vector<SymRef>> providers_;         // family << 32 | name
    /// By family << 32 | name; each stays where it is, as an entry of `names_` does.
    ankerl::unordered_dense::segmented_map<std::uint64_t, Extensions> extensions_;
    FlatMap<std::uint64_t, std::vector<Inclusion>> included_; // family << 32 | name
    FlatMap<Sid, std::vector<Inclusion>> mixed_into_;
    FlatMap<std::uint64_t, std::vector<FileId>> project_usings_; // family << 32 | spec
};

/// Per import row, the innermost namespace it is written in (C# `namespace A { using
/// T = X; }`, PHP); kNone: the file's.
std::vector<std::uint32_t> import_namespaces(const extract::FileFacts& facts);

/// The innermost namespace around definition `row`, or itself; kNone: none is.
std::uint32_t namespace_around(const extract::FileFacts& facts, std::uint32_t row);

/// The one namespace that all the file defines is in, kNone where that is in none. Nothing where
/// it is in several: a name may mean another type in each (C#).
std::optional<std::uint32_t> only_namespace(const extract::FileFacts& facts);

/// The namespace import `row` puts in scope in every file of its project (C# `global
/// using Ext;`); empty for any other import, an alias's (`global using E = Ext;`) too.
std::string_view project_namespace(const extract::FileFacts& facts, std::uint32_t row);

/// Whether `def` is nested in a function or method body.
bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
