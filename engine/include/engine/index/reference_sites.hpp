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

class FileRefs; // index/file_refs.hpp

struct ReferenceSite {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// The resolver proved this site means the symbol. False: a candidate or
    /// heuristic edge, or one of a source that has a proven use and more of the name.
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
    /// Not `certain` though its edge is, by another place of the source: this one the resolver
    /// did not prove.
    bool shared = false;
    /// It neither calls nor writes, by how it stands there (sites_between only).
    bool reads = false;
};

/// Whether reference `ref` neither calls nor writes what it names: `const run = dock`. What is
/// written may be a call: C++'s `: Till(1)`, Ruby's `till.level = 1`.
bool only_reads(const analysis::extract::FileFacts& facts, std::uint32_t ref);

/// The identifier `name` inside `span` of `text` (a reference's range may cover
/// `obj.name` or a whole call); `span` itself when it is not there as a whole word.
analysis::extract::Span identifier_in(std::string_view text, analysis::extract::Span span,
                                      std::string_view name);

/// Whether reference `ref` stands at the name of the method around it, which it is the call of:
/// Ruby's `delegate :total, to: :cart`, called on what `cart` gives.
bool hands_on(const analysis::extract::FileFacts& facts, std::uint32_t ref);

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

/// What an edge from a source to a symbol says of the references it stands for.
enum class EdgeProof : std::uint8_t {
    guess,  // each may mean the symbol
    proven, // it means the symbol, or a definition asked about with it (whole_sets.hpp)
};

EdgeProof proof_of(const QueryEdge& edge) noexcept;

/// Where `user`, a definition or a file's top level, writes `name`, which the definitions `used` of
/// one symbol have, for an edge between the two. Certain where the resolver proved the place, to
/// mean one of `used` or, as well as that, of `together`, what is asked about with it; what it
/// proved to be another symbol is left out. The imports of the whole file too, and none of those
/// is certain: what a statement takes no edge says. `read`: as of reference_sites().
std::vector<ReferenceSite> sites_between(const IndexSnapshot& snap, std::uint32_t user,
                                         std::span<const std::uint32_t> used, std::string_view name,
                                         EdgeProof edge,
                                         std::span<const std::uint32_t> together = {},
                                         FileRefs* read = nullptr);

/// References named `name` inside any of `sources`, whatever they mean: those of a file are gone
/// through once for all of them, and a file of tests has thousands.
void sites_in_sources(const IndexSnapshot& snap, std::span<const std::uint32_t> sources,
                      std::string_view name, bool certain, std::vector<ReferenceSite>& out);

/// Every reference site of dense node `node` (its definition excluded),
/// sorted by file then offset, one per offset. None that is proven to mean another symbol.
/// `together`: nodes that the answer is about as well (NameFamily::together), so that a site which
/// means one of them, whichever, is certain. `read`: what is asked of many symbols shares one, so
/// that no file is gone through again for each; null: of one alone.
std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node,
                                           std::span<const std::uint32_t> together = {},
                                           FileRefs* read = nullptr);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP
