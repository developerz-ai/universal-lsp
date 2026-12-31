// What stands at the other end of a call and of `extends`. The graph has it of what was indexed;
// of a buffer that holds another text each of its references says itself what it means there, as
// the jump at it does. A definition that only the buffer has is an end like any other. What has
// nothing but the name of what is asked about is none.
#ifndef ULSP_ENGINE_SRC_LSP_ENDS_HPP
#define ULSP_ENGINE_SRC_LSP_ENDS_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"

#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <stop_token>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

/// One end of calls: who calls what was asked about, or what that calls.
struct Call {
    /// A definition, or by its `module` what a file runs outside of any.
    Symbol end;
    /// Where the calls are written; none: the file is gone from the disk.
    std::optional<Places::Text> text;
    /// Empty for a call that writes no name: `super(1)`.
    std::vector<analysis::extract::Span> at;
};

std::vector<Call> callers(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop);
std::vector<Call> callees(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop);

/// What type `symbol` says it is built on, and the types that say so of it.
std::vector<Symbol> bases_of(Service& service, const Symbol& symbol, const std::stop_token& stop);
std::vector<Symbol> built_on(Service& service, const Symbol& symbol, const std::stop_token& stop);

/// What implements `symbol`, an interface, a class or a method of one.
std::vector<Symbol> implementations_of(Service& service, const Symbol& symbol,
                                       const std::stop_token& stop);

/// A request about file `file` of `symbol`'s snapshot, which `view` shows.
Asked asked_of(Service& service, const Symbol& symbol, std::uint32_t file, const ViewPtr& view,
               const std::stop_token& stop);

/// The names by which `facts` may write what is called `name`: that, and those its imports give it.
std::set<std::string_view> names_in(const FileFacts& facts, std::string_view name);

/// What reference `ref` of a document means there: the one that is proven, or else each that an
/// edge, a type or its place offers.
std::vector<Symbol> meant(Asked& ask, std::uint32_t ref);

/// Whether `symbol`, a definition of its document, is a function or a type: of what else a function
/// declares for itself the value is called, `const run = dock; run()`.
bool may_be_called(const Symbol& symbol);

/// What an index is known by: the list of its files, which each change makes anew. The address of a
/// snapshot, or of its model, says nothing: the index is published anew when its status alone is
/// another, after any file that is written, and once more when it was saved.
inline const void* identity(const indexer::IndexSnapshot& snap) {
    return snap.files().data();
}

inline bool same_index(const indexer::SnapshotPtr& a, const indexer::SnapshotPtr& b) {
    return a && b && identity(*a) == identity(*b);
}

/// What tells ends apart: a definition of an index, with all that declares it, or of a document
/// alone; or a file.
struct EndKey {
    const void* in = nullptr;
    std::uint32_t node = kNone;
    std::uint32_t def = kNone;
    std::uint32_t module = kNone;

    friend auto operator<=>(const EndKey&, const EndKey&) = default;
};

EndKey key_of(const Symbol& symbol);

/// Each once.
class Ends {
public:
    void add(Symbol symbol) {
        if (known_.insert(key_of(symbol)).second) {
            all_.push_back(std::move(symbol));
        }
    }

    std::vector<Symbol> take() { return std::move(all_); }

private:
    std::vector<Symbol> all_;
    std::set<EndKey> known_;
};

/// An edge from a type to one that it says it is built on.
constexpr bool type_edge(analysis::graph::EdgeKind kind) noexcept {
    using analysis::graph::EdgeKind;
    return kind == EdgeKind::extends || kind == EdgeKind::extends_candidate ||
           kind == EdgeKind::implements;
}

/// What a jump from a place is proven to reach, for who asks about one symbol.
enum class Reaches : std::uint8_t {
    nothing, // proven
    it,
    among, // it and others
    another,
};

Reaches reaches(Asked& ask, const Cursor& cursor, const Symbol& symbol);

inline bool same_definition(const Symbol& a, const Symbol& b) {
    return key_of(a) == key_of(b);
}

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_ENDS_HPP
