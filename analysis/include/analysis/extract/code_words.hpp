// Which words a file has as code, in a byte a word: a scan of the workspace for a name
// (engine/index/name_uses.hpp) reads the files that may spell it and leaves the others
// closed.
//
// A Bloom filter over a file's words. Of a word the file has as code it never says no; of
// one it does not have it says "maybe" once in fifty times, and the file is read for
// nothing. A word that stands in prose alone, a comment or a sentence in a string, is no
// code word: nothing that is written there can use a definition. What is prose is decided
// here for the scan too, or the two would disagree about a use.
#ifndef ULSP_ANALYSIS_EXTRACT_CODE_WORDS_HPP
#define ULSP_ANALYSIS_EXTRACT_CODE_WORDS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"

#include <tree_sitter/api.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// By byte: asked of every one of a text, and std::isalnum is a call that reads the locale.
inline constexpr auto kNameBytes = [] {
    std::array<bool, 256> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = (i >= '0' && i <= '9') || (i >= 'A' && i <= 'Z') || (i >= 'a' && i <= 'z') ||
                 i == '_' || i >= 0x80U;
    }
    return out;
}();

/// A byte of an identifier in most languages; every multi-byte character is one.
constexpr bool name_byte(char c) noexcept {
    return kNameBytes[static_cast<unsigned char>(c)];
}

/// Whether `a::b` of the language goes from `a` to what it has. Elsewhere the sign gives a type,
/// `total :: Int`, or a label its ends, puts an element before a list, `total :: rest`, casts,
/// stands behind what a rule makes, or between the ends of a slice, `rows[first::step]`.
bool joins_a_path(std::string_view language);

/// Whether a grammar gives comments, strings or a document's text this node type.
bool is_prose(std::string_view type);

/// Where the grammar lost count of the quotes, and takes for a string the code between two of
/// them: the first string at or behind an error that a quote opens and that crosses a line. The
/// largest number where it did not.
std::uint32_t quotes_lost_at(TSNode root, std::string_view text);

/// The same of a node in its tree, whose quotes_lost_at() is `lost`. A string from there on is
/// none, nor is one directly in an ERROR node.
bool is_prose(TSNode node, std::uint32_t lost);

/// A file of markup: what its grammar calls prose names things of other languages, in an
/// attribute (`onclick="go()"`, `class="btn"`) and in a template's braces. PHP's is what stands
/// outside its tags.
bool is_page(std::string_view language);

/// `"run"`, `"app.tasks.run"`, `"Tasks::run"`: a string that spells the name at `at` where a
/// framework looks it up, not a sentence that has the word in it.
bool names_it(std::string_view text, std::size_t at, std::size_t length);

/// Whether a grammar gives a string this node type, or the text in one.
bool is_string(std::string_view type);

/// `liveCounts`, `live_counts`: a name of several words, which no sentence has by chance.
bool is_joined(std::string_view name);

/// `run("import { liveCounts } from './a'; liveCounts()")`: whether the string over `string` is a
/// program where the name at `at` stands, and the name is_joined(), not `run`, `SELECT` or `h1`.
bool in_a_program(std::string_view text, Span string, std::size_t at, std::size_t length);

/// The controller of `click->chat#send`, which binds an event of a page to the method at `at`:
/// `chat`; "" where none does. A string may hold several: `click->chat#send input->chat#typed`.
std::string_view bound_by(std::string_view text, std::size_t at, std::size_t length);

/// What the words of a list stand for: `%w[run stop]` of Ruby, `qw(run stop)` of Perl and
/// `~w(run stop)` of Elixir for strings, `%i[run stop]` and `~w(run stop)a` for symbols.
enum class WordList : std::uint8_t { none, strings, symbols };

/// Whether word_list() of a node of this type may be a list.
bool may_list_words(std::string_view type);

/// `node`: the literal itself.
WordList word_list(TSNode node, std::string_view text);

/// The words of `text`: those outside prose, those of a string that is a name (names_it, or one in
/// a word_list), that is a program (in_a_program) or that binds or calls it (bound_by; `"go()"` in
/// Ruby), all of a page's markup
/// (is_page), and the names `facts` have, wherever they stand (YAML keeps its keys
/// in strings). `prose` is find_prose() of its tree, and `guests` the spans another language reads,
/// sorted: what is prose there, its own grammar says, so every word of one counts. Never empty.
std::string code_words(const FileFacts& facts, std::string_view text, std::span<const Prose> prose,
                       std::span<const Span> guests);

/// Whether a file with these code words may have `name` as one, or as several with other
/// characters between (`empty?`, `my-run`). True where they cannot tell: an empty set, of a
/// file nobody read, or a name that has no word (`+`).
bool may_have(std::string_view words, std::string_view name);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_CODE_WORDS_HPP
