// The items a Rust macro is given: `cfg_net! { pub fn connect() {} }`. The grammar leaves
// what a macro is given as tokens. Where a call stands in the place of an item, and all of
// its text reads as items, the file is read as if the call were not there, so that what
// it holds is a definition like any other. Whether the macro hands them on is no fact of
// this file: the resolver asks its rules (FileFacts::given).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_GIVEN_ITEMS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_GIVEN_ITEMS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <memory_resource>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class RustGivenItems {
public:
    /// Of the file `root` is the tree of; that tree must outlive this. A call in a function's
    /// body is left alone. So is one whose text is no plain list of items, such as
    /// `lazy_static! { static ref A: u8 = 1; }` and `mock! { Foo {} }`, or holds one its
    /// place has none of (a `fn f(&self)` in no `impl`): it is a language of the macro's own.
    /// Fails with `Cancelled` on stop.
    static core::Result<RustGivenItems> read(const TSLanguage* language, TSNode root,
                                             std::string_view source, const std::stop_token& stop);

    /// No call of the file is given items.
    bool empty() const noexcept { return calls_.empty(); }

    /// The tree of the file without the calls: every node where the text has it. Not of a
    /// file that has none.
    TSNode root() const { return ts_tree_root_node(tree_.get()); }

    /// The names the macros are called by, which root() has not.
    std::vector<TSNode> names() const;

    /// FileFacts::given, and which definitions and `use`s of `facts` are those items.
    void into(FileFacts& facts, std::string_view source, std::pmr::memory_resource* scratch) const;

private:
    class Reader;

    struct Call {
        TSNode macro{}; // `cfg_net`, `a::cfg_net`
        Span text;      // between the brackets
        std::uint32_t outer = kNone;
        bool conditional = false; // `#[cfg(..)] cfg_net! { .. }`
    };

    /// An item, by where it starts, and the call it is given to.
    struct Item {
        std::uint32_t begin = 0;
        std::uint32_t call = 0;
    };

    std::vector<Call> calls_;              // in document order
    std::vector<Item> items_;              // the same
    std::vector<Span> blanks_;             // what the parser is not shown, the same
    std::vector<parse::TreeHandle> texts_; // of each call's text: names of calls in it
    parse::TreeHandle tree_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_GIVEN_ITEMS_HPP
