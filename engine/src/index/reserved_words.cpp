#include "index/reserved_words.hpp"

#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;

/// The keywords of a plugin that are ordinary names where the language does not look for them:
/// `fun open()` of Kotlin, `string()` of TypeScript. A type is called none of them.
struct Contextual {
    std::string_view language;
    std::string_view words; // each between blanks
};

constexpr std::array<Contextual, 11> kContextual{{
    {"cpp", " final override "},
    {"csharp", " async await get global init nameof partial record required set var when where "
               "with yield "},
    {"elixir", " alias case cond def defdelegate defexception defguard defguardp defimpl defmacro "
               "defmacrop defmodule defoverridable defp defprotocol defstruct for if import quote "
               "raise receive require reraise super throw try unless unquote unquote_splicing use "
               "with "},
    {"java", " permits record sealed var "},
    {"javascript", " async from of "},
    {"kotlin", " abstract actual annotation by catch companion const constructor crossinline data "
               "enum expect external final finally get import infix init inline inner internal "
               "lateinit noinline open operator out override private protected public reified "
               "sealed set suspend tailrec value vararg where "},
    {"php", " enum readonly "},
    {"python", " case match self "},
    {"ruby", " attr_accessor attr_reader attr_writer begin next private protected public require "
             "require_relative then "},
    {"swift", " actor any async await final indirect lazy mutating nonisolated open override "
              "required some unowned weak "},
    {"typescript", " abstract any as async boolean declare from infer is keyof namespace never "
                   "number object of override readonly satisfies string type unknown "},
}};

bool is_contextual(std::string_view language, std::string_view word) {
    const auto own = std::ranges::find(kContextual, language == "tsx" ? "typescript" : language,
                                       &Contextual::language);
    const auto spaced = ' ' + std::string(word) + ' ';
    return own != kContextual.end() && own->words.find(spaced) != std::string_view::npos;
}

} // namespace

bool checks_targets(std::string_view language) {
    return language == "typescript" || language == "tsx" || language == "java" ||
           language == "rust" || language == "csharp";
}

bool is_reserved(const analysis::parse::Language& language, std::string_view word, DefKind kind) {
    const auto id = language.id();
    const auto& keywords = language.completion().keywords;
    const bool any_name = (kind == DefKind::method || kind == DefKind::field) &&
                          (id == "php" || speech(id) == speech("typescript"));
    return !any_name && !checks_targets(id) &&
           std::ranges::find(keywords, word) != keywords.end() &&
           (analysis::extract::names_type(kind) || !is_contextual(id, word));
}

} // namespace ulsp::indexer
