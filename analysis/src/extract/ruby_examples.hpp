// RSpec: what `described_class` stands for, and what a `let` or a `subject` gives.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_EXAMPLES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_EXAMPLES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "nested_spans.hpp"
#include "ruby_factories.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

inline constexpr std::string_view kDescribedClass = "described_class";

/// The constant that `described_class` stands for at `at`: of the innermost `describe` or
/// `context` around it that is given one. A null node for none.
TSNode described_by(TSNode at, std::string_view source);

/// `describe Shop::Till do`: the group, and the class it describes as it is written there.
struct Described {
    Span group;
    std::string type;
};

/// Which class is described at one place after another, in document order: one pass over the
/// groups, however many there are and however deep they nest.
class DescribedClasses {
public:
    /// `groups`: in document order, an outer one first; they outlive this.
    explicit DescribedClasses(const std::vector<Described>& groups);

    /// The class described where byte `at` is, "" for none. `at` never decreases.
    std::string_view at(std::uint32_t at);

    /// Groups looked at so far: the work, for the test that bounds it.
    std::uint64_t checks() const noexcept { return spans_.checks(); }

private:
    const std::vector<Described>& groups_;
    NestedSpans spans_;
};

/// The class of which `let(:till) { Till.new(1) }`, a call with a block, gives an instance, or
/// what one of `factories` makes (made_by_factory); "" where its block says no such thing. Asked in
/// document order.
std::string made_by_block(TSNode call, std::string_view source, DescribedClasses& described,
                          const FactoryNames& factories);

/// Makes each `described_class` of the references a use of the class it stands for, as if its
/// name were written there.
void name_described(FileFacts& facts, const std::vector<Described>& groups);

/// Gives a `subject` that nothing in the file defines its type: an instance of the class described.
void type_subject(FileFacts& facts, const std::vector<Described>& groups);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_EXAMPLES_HPP
