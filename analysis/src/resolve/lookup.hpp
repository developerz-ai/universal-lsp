// Name lookup for one file's references, in the order ADR 0010 fixes:
// local scope -> imported names -> same module -> globally unique name, with
// the enclosing namespaces and C++ using-directives (using.cpp) tried before
// the global step. A member access (`x.m()`) goes through receiver typing
// first (receivers.cpp). Another file's internal-linkage definition
// (Visibility::file) is never a target.
//
// More than one target is never a certain edge: it is a candidate set,
// capped at kCandidateCap; past the cap the reference is counted, not fanned
// out. Every name a lookup touches is recorded in `consulted`, which is what
// lets the reverse index re-resolve exactly the files a change can affect.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP

#include "file_set.hpp"
#include "project_config.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// One C++ using statement: a file's directive or declaration, by index.
struct UsingRef {
    FileId file = 0;
    bool directive = false;
    std::uint32_t k = 0;

    friend bool operator==(UsingRef, UsingRef) = default;
};

struct Workspace {
    explicit Workspace(std::string root) : config(std::move(root)) {}

    StringPool strings;
    FileSet files;
    ProjectConfig config;
    std::vector<FileRecord> records;
    QualifiedNames names;
    ReverseNames reverse;
    /// Namespace-scope C++ using statements by the namespace they are written
    /// in (interned qualified name; "" for the global one): what an includer
    /// sees, and what a directive naming that namespace brings in too.
    FlatMap<Sid, std::vector<UsingRef>> namespace_usings;
    /// Files with any using statement: a change to another file's using
    /// statements may change what theirs reach.
    FlatSet<FileId> using_files;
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
    };

    /// (files, name) -> its walk, for the same batch.
    std::map<std::pair<std::vector<FileId>, Sid>, ExportWalk> export_walks;
};

/// A reference's Tier 3 receiver type (FileFacts `receiver_type`).
struct TypeHint {
    extract::TypeVia via = extract::TypeVia::none;
    std::string_view text;
};

struct Outcome {
    enum class Kind : std::uint8_t { none, resolved, candidates, parked, over_cap, external };

    Kind kind = Kind::none;
    graph::Provenance provenance = graph::Provenance::resolved;
    std::vector<SymRef> targets;
    std::uint32_t count = 0;

    static Outcome of(std::vector<SymRef> targets, graph::Provenance certain);

    bool found() const noexcept { return kind == Kind::resolved || kind == Kind::candidates; }

    bool certain() const noexcept { return kind == Kind::resolved; }
};

/// Declared in a class body (a C++ `virtual f() = 0;` is a function there).
bool in_class(const extract::FileFacts& facts, std::uint32_t def);

/// Which definition kinds a reference context can land on.
bool accepts(extract::RefContext context, extract::DefKind kind) noexcept;

/// `facts`' re-export statements (spec and names), in order: a change to
/// them is a change to the file's export surface.
std::vector<std::string> reexports_of(const extract::FileFacts& facts);

/// Every name `facts` (the file `importer`) re-exports: the names a
/// `export { a } from` lists, every export of an `export * from` target
/// (transitively). A lookup of one of them through this file depends on its
/// re-export statements; the reverse index re-resolves those lookups by name.
void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out);

/// Fills `record`'s using_* tables from its facts (build_record).
void index_usings(StringPool& strings, FileRecord& record);

/// `file`'s namespace-scope using statements in/out of Workspace::namespace_usings.
void add_usings(Workspace& ws, FileId file);
void remove_usings(Workspace& ws, FileId file);

/// What `record`'s using statements say, position aside: a change to it
/// re-resolves its includers and every file with using statements.
std::vector<std::string> using_surface(const FileRecord& record);

class Lookup {
public:
    /// `consulted` and `stems` collect what the lookups depended on: names
    /// (ReverseNames) and import-spec stems of re-exports followed.
    Lookup(Workspace& ws, FileId file, FlatSet<Sid>& consulted, std::vector<std::string>& stems);

    Outcome resolve(std::uint32_t ref);

    /// The bare-name chain (no receiver) for `name` seen from `enclosing`.
    Outcome by_name(std::string_view name, extract::RefContext context, std::uint32_t enclosing);

    /// A type name resolved to exactly one class-like definition, or nullopt.
    std::optional<SymRef> type_named(std::string_view name, std::uint32_t enclosing,
                                     graph::Provenance& provenance);

private:
    // lookup.cpp
    Outcome local(Sid name, extract::RefContext context, std::uint32_t enclosing);
    Outcome imported(Sid name, std::string_view text, extract::RefContext context);
    Outcome same_module(Sid name, extract::RefContext context);
    Outcome nested(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    // using.cpp
    /// `text` brought into scope at the reference being resolved (`at_`,
    /// inside `enclosing`) by this file's C++ using statements that reach it:
    /// `using a::b::T;` -> `a::b::T`, `using namespace a::b;` -> `a::b::text`,
    /// each operand looked up from the statement's namespace outward.
    Outcome used(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    Outcome global(Sid name, extract::RefContext context, bool member);
    /// `name` in the export tables of `files`, following re-exports
    /// (`export * from`, `export { name } from`) where a file has none.
    Outcome in_exports(std::span<const FileId> files, std::string_view name,
                       extract::RefContext context);
    void walk_exports(std::span<const FileId> files, Sid name, std::string_view text,
                      std::uint32_t depth, std::vector<FileId>& visited,
                      Workspace::ExportWalk& out);

    // receivers.cpp
    /// `path`: the receiver is a qualifier (`T::m`), not a value.
    Outcome member(std::string_view receiver, bool path, std::string_view name,
                   extract::RefContext context, std::uint32_t enclosing, const TypeHint& hint);
    /// `name` on a receiver Tier 3 typed: certain when the type resolves to
    /// exactly one class (or qualified owner) that has the member.
    Outcome typed(const TypeHint& hint, std::string_view name, extract::RefContext context,
                  std::uint32_t enclosing);
    Outcome member_of_type(std::string_view type, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);
    std::vector<SymRef> member_of(SymRef owner, std::string_view name, extract::RefContext context,
                                  int depth);
    /// The class a `self`/`this` inside `enclosing` means: a class-like
    /// ancestor, or the owner named by a qualified method (`impl Foo`, Go
    /// receivers: `Foo::m`, `Foo.m`).
    std::optional<SymRef> owner_of(std::uint32_t enclosing);
    /// `receiver<sep>name` by qualified name, looked up as C++ and Ruby do:
    /// inside each class-like scope enclosing `enclosing`, innermost first,
    /// then at the top level (`cache::f` in `ulsp::cli` finds `ulsp::cache::f`).
    Outcome qualified(std::string_view receiver, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing);
    std::optional<std::uint32_t> binding(Sid name, std::uint32_t enclosing) const;
    /// `o` without free functions where a value's member is never one
    /// (FileRecord::members_only).
    Outcome members(Outcome o) const;

    bool visible_from(std::uint32_t scope, std::uint32_t enclosing) const;

    /// A workspace-table entry this file may land on: not another file's
    /// internal-linkage definition.
    bool reachable(const NameEntry& e) const { return !e.file_local || e.ref.file == file_; }

    Sid consult(std::string_view text);

    const FileRecord& rec(FileId id) const { return ws_.records[id]; }

    Workspace& ws_;
    FileId file_;
    const FileRecord& self_;
    FlatSet<Sid>& consulted_;
    std::vector<std::string>& stems_;
    /// Re-export statements (file << 32 | import) whose stems are in stems_.
    FlatSet<std::uint64_t> stemmed_;
    /// Where the reference being resolved starts (bytes): a using statement
    /// written after it does not apply. Past the end outside resolve().
    std::uint32_t at_ = ~std::uint32_t{0};
    /// Per using statement (UsingRef key): the qualified name its operand
    /// means (`""`: none in the workspace), once asked. Valid for this Lookup
    /// (one file's batch).
    std::map<std::uint64_t, std::string> using_targets_;
    /// The qualified name `u`'s operand means, cached in using_targets_.
    const std::string& using_target(UsingRef u);
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
