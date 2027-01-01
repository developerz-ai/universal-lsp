// What the index says of a file's references, for a buffer that holds another text by now. An edge
// is of a definition as it was indexed: `f()` in it may stand as it did, and the import above it
// take another `f`. So who reads the graph for such a buffer asks here what still holds, and who
// finds a definition by its name alone, with no edge, whether the text can mean it.
#ifndef ULSP_ENGINE_SRC_LSP_UNSAVED_HPP
#define ULSP_ENGINE_SRC_LSP_UNSAVED_HPP

#include "engine/index/file_record.hpp"
#include "lsp/asked.hpp"
#include "lsp/looks.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// A buffer beside the text of its file that was indexed. A reference of the buffer means what
/// those of that text did that stood in the same definition and were written the same way, on a
/// value of the same type, below the same statements that say what the name is; and that only
/// while the names which the file wrote come from where they did: its imports, its own
/// definitions, their types and their bases.
class Compared {
public:
    /// Where references of the indexed text begin that are all written alike.
    using Alike = std::vector<std::uint32_t>;

    /// `buffer` must outlive it.
    Compared(indexer::RecordPtr record, const FileFacts& buffer);

    const indexer::RecordPtr& record() const noexcept { return record_; }

    /// Those that were as reference `ref` of the buffer is; null: it is new, it is written in
    /// another way, what it goes by is another, or it does not say what it is called on.
    const Alike* as(std::uint32_t ref) const;

    /// Those that were written as `ref` is, whatever the names of the file come from by now: they
    /// prove nothing of it, and what was a guess of them is one of it. Null: there are none.
    const Alike* written_as(std::uint32_t ref) const;

    /// Whether the names of the file come from where they did.
    bool same_names() const noexcept { return same_names_; }

private:
    /// Of the references that write one name.
    struct Named {
        std::map<std::string, Alike> looks; // of the indexed text
        std::map<std::uint32_t, const Alike*> as;
    };

    const Named& named(std::string_view name) const;

    indexer::RecordPtr record_;
    const FileFacts& buffer_;
    Looks before_;
    Looks now_;
    bool same_names_ = false;
    mutable std::mutex mutex_;
    mutable std::map<std::string_view, Named> named_; // under mutex_; none ever goes
};

/// A reference of a buffer that means a symbol, or may.
struct LiveUse {
    std::uint32_t ref = 0;
    bool certain = false;
    /// It is not as it was, and its text does not say what it means: only the name speaks for it.
    bool open = false;
    /// It is certain by its text, and the index would not say so.
    bool by_text = false;
};

/// Where the document of `ask`, a buffer that is not the text the index read, uses `symbol`, a row
/// of the index, which has `sites` of it there. A reference that stands as it did means what it
/// did: in the same definition, written the same way, on a value of the same type, below the same
/// statements that say what its name is, while the names which the file writes come from where they
/// came from. What any other means its own text says: to the index, which knows no type that only a
/// buffer has, and beyond that by the type of what it is called on.
std::vector<LiveUse> live_uses(Asked& ask, const Symbol& symbol,
                               std::span<const indexer::ReferenceSite> sites);

/// What a string names that a language reads a type from: `other: "Item"`, `class_name: "Item"`.
/// The one type of the name there, proven; empty where there is none, or several. nullopt: the
/// reference at the cursor is in no string.
std::optional<std::vector<Symbol>> type_in_a_string(Asked& ask, const Cursor& cursor);

/// Which definitions of the index the name at `cursor` can be, by its text: none where more than a
/// few have it, or where the text is the one that was indexed.
std::vector<Symbol> proven_by_text(const Asked& ask, const Cursor& cursor);

/// Adds the definitions of the index that have the name at `cursor`, all but the rows `but` and up
/// to kMaxGuesses: guesses, for which nothing else speaks.
void add_namesakes(Asked& ask, const Cursor& cursor, const std::set<Row>& but,
                   std::vector<Symbol>& out);

/// Of `found`, what the edges say that the reference at `cursor` means: they are of all that
/// `source`, the node around it, writes, so of several each keeps the places that it is of. Where
/// the document is not the text that was indexed, a reference that is not as it was means what its
/// own text says, which leaves out some of them and proves others. Where it leaves out all,
/// whatever else has the name is a guess.
void hold_to_text(Asked& ask, const Cursor& cursor, std::uint32_t source,
                  std::vector<Symbol>& found);

/// The same of a name that no edge explains, where `found` are the definitions of the document that
/// it sees. One that the text leaves open is proven by its place only for a name that stands alone:
/// `open()` is the one around it, `door.open()` any. Where the index has not all of them,
/// in_sight.hpp says it.
void hold_in_sight(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found);

/// The same of a member that no guess is offered for, Python's `door.open`: what the text gives the
/// value in front of it, and nothing where the document is the text that was indexed.
void hold_to_value(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_UNSAVED_HPP
