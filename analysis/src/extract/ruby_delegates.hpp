// Ruby: a method that a call writes, which hands what it is called with to another object:
// `delegate :total, to: :cart` of Active Support, `def_delegators :@cart, :total` of Forwardable.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_DELEGATES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_DELEGATES_HPP

#include <tree_sitter/api.h>

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// One such method (`@definition.method.delegated`).
struct RubyDelegate {
    TSNode calls{};          // the symbol that names what it calls: `:total`
    std::string_view on;     // on what: `cart`, `@cart`, `Config`, `class`; empty: not a name
    std::string_view prefix; // `cart` of the method `cart_total`; empty for none
    bool hidden = false;     // `private: true`
};

/// What the call around `name`, the symbol that names the method, says of it. Nothing where that
/// is no delegation: `delegate :run` says nobody to hand it to, and `:to` is no method.
std::optional<RubyDelegate> ruby_delegate(TSNode name, std::string_view source);

/// Where to look for what `delegate` hands to, from an instance of the class called `owner`, or
/// with `on_class` from the class: a path as Refs::receiver_type has it; "" where a name says it.
std::string delegate_path(const RubyDelegate& delegate, std::string_view owner, bool on_class);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_DELEGATES_HPP
