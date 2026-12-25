// Pages: files of markup, where the names of other languages stand in what the grammar calls
// prose. `onclick="go()"` uses a script's function, `class="btn x"` a style sheet's class,
// `{{ user.full_name }}` a method of the program that fills the page in.
//
// What a place in one means is mostly not known. The rules here say where such a name can
// stand; a place that can have it, and no rule tells apart, is a use nobody explained.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_PAGES_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_PAGES_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ulsp::indexer {

/// Whether `language` is text that says how things are set up, or is written for people: no code
/// that makes a page or runs a test.
bool is_data(std::string_view language);

/// Whether a file of `language` can use a name of the languages `group` (speech()), another
/// group than its own: a page a script's, any code a class of a style sheet.
bool uses_names_of(std::string_view language, std::string_view group);

/// Whether every word by which a file of `language` can use a name of `group` is in its set of
/// code words (analysis/extract/code_words.hpp), those in attributes and strings too.
bool words_are_whole(std::string_view language, std::string_view group);

/// Whether Stimulus' controller `id` is the one in the file at `path`: `chat` that in
/// chat_controller.js.
bool names_controller(std::string_view id, std::string_view path);

/// Whether `at` is in code a template has in its text: `{{ total }}`, `{% if total %}`,
/// `<%= total %>`, and outside a script `${total}` and `@if (total)`. No comment (`{# total #}`).
bool in_template_code(std::string_view text, std::size_t at, bool in_script);

/// The name of the attribute whose value has `at` in it, read from the text alone, for the
/// markup PHP leaves unparsed: "" between tags.
std::string_view attribute_of_text(std::string_view text, std::size_t at);

/// Whether `at` is between `<script>` and its end.
bool in_script_element(std::string_view text, std::size_t at);

/// Whether HTML itself says what the value of `attribute` is, and it is no code: `class`,
/// `href`, `alt`. An event's, a directive's and one nobody knows are not.
bool plain_attribute(std::string_view attribute);

/// Whether `at` is in the arguments of a call that joins class names: `clsx({ btn: on })`.
bool in_class_list_call(std::string_view text, std::size_t at);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_PAGES_HPP
