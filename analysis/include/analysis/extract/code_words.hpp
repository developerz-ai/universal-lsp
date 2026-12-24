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

#include <tree_sitter/api.h>

#include <array>
#include <cstddef>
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

/// Whether a grammar gives comments, strings or a document's text this node type.
bool is_prose(std::string_view type);

/// A file of markup: what its grammar calls prose names things of other languages, in an
/// attribute (`onclick="go()"`, `class="btn"`) and in a template's braces. PHP's is what stands
/// outside its tags.
bool is_page(std::string_view language);

/// `"run"`, `"app.tasks.run"`, `"Tasks::run"`: a string that spells the name at `at` where a
/// framework looks it up, not a sentence that has the word in it.
bool names_it(std::string_view text, std::size_t at, std::size_t length);

/// The words of `text`: those outside prose, those of a string that is a name (names_it), all of
/// a page's markup (is_page), and the names `facts` have, wherever they stand (YAML keeps its keys
/// in strings). `root` is its tree and `guests` the spans another language reads, sorted: what is
/// prose there, its own grammar says, so every word of one counts. Never empty.
std::string code_words(const FileFacts& facts, TSNode root, std::string_view text,
                       std::span<const Span> guests);

/// Whether a file with these code words may have `name` as one, or as several with other
/// characters between (`empty?`, `my-run`). True where they cannot tell: an empty set, of a
/// file nobody read, or a name that has no word (`+`).
bool may_have(std::string_view words, std::string_view name);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_CODE_WORDS_HPP
