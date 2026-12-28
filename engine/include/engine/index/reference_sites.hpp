// Where a symbol is referenced, to the byte: the graph says which definition
// (or file top level) references it; the referencing file's facts say where.
// What `rename` (MCP and LSP), `references` and code lenses read, so they can
// never disagree on what "a reference" is.
#ifndef ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP
#define ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct ReferenceSite {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// The resolver proved this site means the symbol. False: a candidate or
    /// heuristic edge, or a source that also reaches another same-name symbol.
    bool certain = true;
    std::uint32_t source = 0; // the referencing dense node
    std::uint32_t line = 0;   // 0-based, of `begin`
    /// The name in an import statement, not a use.
    bool import = false;
    /// A keyword label (parameter_sites only).
    bool keyword = false;
    /// An assignment to the name (parameter_sites only).
    bool write = false;
    /// What stands there instead of the symbol's name (callers.hpp); "" for the name.
    std::string as{};
    /// Not `certain` for want of a look alone (settled_sites): nothing speaks against its edge.
    bool unread = false;
    /// Not `certain` though its edge is: the source reaches another symbol of the name as well.
    bool shared = false;
};

/// The identifier `name` inside `span` of `text` (a reference's range may cover
/// `obj.name` or a whole call); `span` itself when it is not there as a whole word.
analysis::extract::Span identifier_in(std::string_view text, analysis::extract::Span span,
                                      std::string_view name);

/// Whether the word at `begin` is another one that a framework runs the method `name` for
/// (extract::kRun): `perform_later` of `perform`.
bool run_for(const analysis::extract::FileFacts& facts, std::string_view name, std::uint32_t begin);

/// Whether reference `ref` stands at the name of the method around it, which it is the call of:
/// Ruby's `delegate :total, to: :cart`, called on what `cart` gives.
bool hands_on(const analysis::extract::FileFacts& facts, std::uint32_t ref);

/// The method whose name at `begin` is as well the name of what it calls on another object:
/// `total` of Ruby's `delegate :total, to: :cart`. kNone: none stands there.
std::uint32_t delegator_at(const analysis::extract::FileFacts& facts, std::uint32_t begin);

/// Edges of code that uses what they lead to (not structure, not history). A method that
/// overrides another does not: nothing in it names that one.
bool is_dependency(analysis::graph::EdgeKind kind) noexcept;

/// A parameter: row `parameter` of FileFacts::params of snapshot file `file`.
struct ParameterRef {
    std::uint32_t file = 0;
    std::uint32_t parameter = 0;
};

/// The parameter keyword label `reference` of `file` binds, as indexed.
std::optional<ParameterRef> keyword_parameter(const IndexSnapshot& snap, std::uint32_t file,
                                              std::uint32_t reference);

/// Where an indexed parameter is used: the keyword labels bound to it, then
/// the reads and writes in its function body it binds, sorted by file then offset.
std::vector<ReferenceSite> parameter_sites(const IndexSnapshot& snap, ParameterRef parameter);

/// References named `name` inside `source` (a definition, or a file's top level).
void sites_in_source(const IndexSnapshot& snap, std::uint32_t source, std::string_view name,
                     bool certain, std::vector<ReferenceSite>& out);
/// The same inside any of `sources`: the references of a file are gone through once for all of
/// them, and a file of tests has thousands.
void sites_in_sources(const IndexSnapshot& snap, std::span<const std::uint32_t> sources,
                      std::string_view name, bool certain, std::vector<ReferenceSite>& out);

/// Every reference site of dense node `node` (its definition excluded),
/// sorted by file then offset, one per offset. `together`: nodes that the answer is about as
/// well (NameFamily::together), so that a site which means one of them, whichever, is certain.
std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node,
                                           std::span<const std::uint32_t> together = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP
