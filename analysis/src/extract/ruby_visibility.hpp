// Ruby: what the body of a class or module says of its methods. `private` makes one that nothing
// but `self` and a bare name can call, `protected` one that only its kind can, `module_function`
// one that the module itself answers to.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_VISIBILITY_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_VISIBILITY_HPP

#include "analysis/parse/ts_handles.hpp"
#include "def_attributes.hpp"
#include "nested_spans.hpp"

#include <cstdint>
#include <memory_resource>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {

/// By where its definition starts, a `def` or the symbol of an `attr_reader`: a method that is
/// private or protected.
using RubyHidden = std::pmr::unordered_map<std::uint32_t, Visibility>;

/// Adds those of `owner`'s body and of its `class << self`. One that may be made public again is
/// none.
void ruby_hidden_methods(TSNode owner, std::string_view source, RubyHidden& found);

/// Of one file, asked about its definitions in document order: an owner before its methods.
class RubyMethods {
public:
    /// `other_self`: the blocks that run on another object than the class around.
    RubyMethods(std::string_view source, std::span<const Span> other_self,
                std::pmr::memory_resource* scratch)
        : source_(source), scratch_(scratch), other_self_(other_self), exposed_(scratch),
          hidden_(scratch) {}

    /// Puts into `head` what is said of the definition `node`. `on_class`: its query says that the
    /// class itself has it; `alone`: no other definition is around it.
    void read(DefKind kind, TSNode node, bool on_class, bool alone, HeadAttributes& head);

private:
    std::string_view source_;
    std::pmr::memory_resource* scratch_;
    NestedSpans other_self_;
    std::pmr::unordered_set<std::uint32_t> exposed_; // where each `module_function` starts
    RubyHidden hidden_;
    /// Where each starts that ruby_rebinding() finds; read at the first method.
    std::optional<std::pmr::unordered_set<std::uint32_t>> rebinding_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_VISIBILITY_HPP
