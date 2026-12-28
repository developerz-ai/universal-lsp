// Where a file's text is prose, by its grammar: comments, strings, and what a page says between
// its tags. A scan of the workspace for a name (engine/index/name_uses.hpp) asks what a place
// means, and of most places that no reference is at the answer is that somebody wrote about the
// thing. An extraction has the tree in its hands, so it writes down where; without that a scan
// parses the whole file again to find out (django: 48 of the 77 files that one `explore` parsed).
#ifndef ULSP_ANALYSIS_EXTRACT_PROSE_HPP
#define ULSP_ANALYSIS_EXTRACT_PROSE_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse {
class InjectionNodes;
}

namespace ulsp::analysis::extract {

enum class ProseKind : std::uint8_t {
    comment,
    string,
    /// A regular expression, a character, the text in a JSX element.
    other,
    /// The page around a program (PHP outside of its tags): no prose, it names things.
    page,
};

/// A stretch whose innermost node is prose: `"a ${run} b"` is two of them.
struct Prose {
    Span span;
    ProseKind kind = ProseKind::comment;

    friend bool operator==(const Prose&, const Prose&) = default;
};

/// Finds the prose of a tree, in order, as somebody goes by every node of it. `page`: the text is a
/// page's (is_page). The words of a word_list (code_words.hpp) are in none: they name things.
///
/// A walk over a tree costs what this makes of the nodes: whoever needs one for something else
/// tells this of each node, and a file is walked over once less.
class ProseFinder {
public:
    ProseFinder(TSNode root, std::string_view text, bool page);

    /// The root, or the next child of around().
    void enter(TSNode node) {
        if (!open_.empty()) {
            auto& [around, parent, list] = open_.back();
            if (!parent) {
                parent = true;
                list = is_list(around);
                lists_ += list ? 1U : 0U;
            }
            add(around, ts_node_start_byte(node));
        }
        open_.push_back({node});
    }

    /// around(), whose children were all told of.
    void leave() {
        const auto& [node, parent, list] = open_.back();
        add(node, ts_node_end_byte(node));
        lists_ -= list ? 1U : 0U;
        open_.pop_back();
    }

    /// The node entered last and not left; null before the root.
    const TSNode* around() const noexcept { return open_.empty() ? nullptr : &open_.back().node; }

    std::vector<Prose> take() noexcept { return std::move(found_); }

private:
    enum class Kind : std::uint8_t { unknown, code, prose, page, may_be_a_list };

    struct Open {
        TSNode node{};
        bool parent = false; // a child of it was entered
        bool list = false;   // a word_list, as far as that is asked: of a parent
    };

    /// The text from where the last call ended up to `end` is of `node` and of none in it.
    void add(TSNode node, std::uint32_t end);
    Kind kind_of(TSNode node);
    bool is_list(TSNode node);

    std::string_view text_;
    bool page_;
    bool errors_;
    std::uint32_t lost_;
    std::uint32_t at_;
    std::size_t lists_ = 0; // of `open_`
    std::vector<Open> open_;
    std::vector<Kind> known_; // by grammar symbol
    std::vector<Prose> found_;
};

/// The same by a walk of its own, which shows each node to `embedded`, if there is one.
void find_prose(ProseFinder& prose, TSNode root, parse::InjectionNodes* embedded);

/// `prose` as ProseMap reads it, some 3 bytes for each: the stretches that have a word, and that no
/// language of `guests`, sorted, reads by a grammar of its own. Those of one kind without a word
/// between them are one: the lines of a comment, the strings of a list.
std::string encode_prose(std::span<const Prose> prose, std::string_view text,
                         std::span<const Span> guests);

/// What encode_prose() wrote. Of a place that is in no stretch it says nothing: that may be code,
/// a word of a list or a guest's.
class ProseMap {
public:
    /// Of a file of which nothing is known.
    ProseMap() = default;
    /// Empty: nothing is known either. Throws InvariantError for bytes encode_prose() never wrote.
    explicit ProseMap(std::string_view encoded);

    bool known() const noexcept { return known_; }

    /// The kind of the stretch that holds all of [begin, end), which begins and ends with a byte of
    /// a word (name_byte): the `+` between two strings is of neither.
    std::optional<ProseKind> at(std::uint32_t begin, std::uint32_t end) const;

private:
    bool known_ = false;
    std::vector<Prose> prose_;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PROSE_HPP
