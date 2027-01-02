// The references of a buffer beside those of the text that was indexed (unsaved.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_COMPARED_HPP
#define ULSP_ENGINE_SRC_LSP_COMPARED_HPP

#include "engine/index/file_record.hpp"
#include "lsp/looks.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// A buffer beside the text of its file that was indexed. A reference of the buffer means what
/// those of that text did that stood in the same definition (def_like) and were written the same
/// way, on a value of the same type, below the same statements that say what the name is; and that
/// only while the names which the file wrote come from where they did: its imports, its own
/// definitions, their types and their bases.
class Compared {
public:
    /// Where references of the indexed text begin that are all written alike.
    using Alike = std::vector<std::uint32_t>;

    /// `buffer` must outlive it.
    Compared(indexer::RecordPtr record, const analysis::extract::FileFacts& buffer);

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

    /// Which of its name definition `def` of the buffer was in the indexed text. Under mutex_.
    std::uint32_t ordinal_before(std::uint32_t def) const;

    indexer::RecordPtr record_;
    const analysis::extract::FileFacts& buffer_;
    Looks before_;
    Looks now_;
    bool same_names_ = false;
    mutable std::mutex mutex_;
    mutable std::map<std::string_view, Named> named_;         // under mutex_; none ever goes
    mutable std::map<std::uint32_t, std::uint32_t> ordinals_; // ordinal_before(), under mutex_
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_COMPARED_HPP
