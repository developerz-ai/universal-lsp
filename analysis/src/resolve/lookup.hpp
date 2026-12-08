// Name lookup for one file's references, in the order ADR 0010 fixes:
// local scope -> imported names -> same module -> globally unique name. A
// member access (`x.m()`) goes through receiver typing first (receivers.cpp).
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

#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace {
    explicit Workspace(std::string root) : config(std::move(root)) {}

    StringPool strings;
    FileSet files;
    ProjectConfig config;
    std::vector<FileRecord> records;
    QualifiedNames names;
    ReverseNames reverse;
    std::uint64_t candidates_examined = 0;
    /// References resolved through a Tier 3 receiver type (cumulative).
    std::uint64_t typed_receivers = 0;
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

/// Which definition kinds a reference context can land on.
bool accepts(extract::RefContext context, extract::DefKind kind) noexcept;

class Lookup {
public:
    Lookup(Workspace& ws, FileId file, FlatSet<Sid>& consulted);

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
    Outcome global(Sid name, extract::RefContext context, bool member);
    Outcome in_exports(std::span<const FileId> files, std::string_view name,
                       extract::RefContext context);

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
    Outcome qualified(std::string_view receiver, std::string_view name,
                      extract::RefContext context);
    std::optional<std::uint32_t> binding(Sid name, std::uint32_t enclosing) const;

    bool visible_from(std::uint32_t scope, std::uint32_t enclosing) const;
    Sid consult(std::string_view text);

    const FileRecord& rec(FileId id) const { return ws_.records[id]; }

    Workspace& ws_;
    FileId file_;
    const FileRecord& self_;
    FlatSet<Sid>& consulted_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
