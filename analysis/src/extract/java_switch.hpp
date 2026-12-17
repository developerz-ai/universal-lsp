// What a name after `case` is in Java: in `switch (color)` over an enum it is
// `color.RED`, the enum's own whatever else is called RED. Over a number or a
// string it is an ordinary constant, looked up as any other name.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_JAVA_SWITCH_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_JAVA_SWITCH_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/scoped_rows.hpp"
#include "lexical_hints.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// The case labels of one Java file. What its variables are declared as is read once,
/// at the first label.
class JavaSwitches {
public:
    explicit JavaSwitches(std::string_view source) : source_(source) {}

    /// The receiver `label` has as a case label; nullopt when it is none, or is an
    /// ordinary constant. kCaseLabel when the type switched over is not told, kLocal
    /// when the constant is a local variable: no reference to anything indexed.
    std::optional<Receiver> receiver(TSNode label);
    static constexpr std::string_view kLocal = "?local";

private:
    /// What a declared type makes of the labels of a switch over it.
    enum class Type : std::uint8_t { unknown, constant, enumeration };

    void read_declarations(TSNode root);
    void declare(TSNode name, Type type, TSNode scope, std::uint32_t from, bool member = false);
    /// A pattern's `name`, where its match is proven.
    void pattern(TSNode name, Type type, TSNode root);
    Type type_of(TSNode type, TSNode value) const;
    Type switched_over(TSNode selector);
    /// The declaration of `name`, the innermost around it.
    std::optional<std::uint32_t> declared(TSNode name);

    std::string_view source_;
    /// Variable -> where it is declared; the row is its Type, and kField for a field.
    ScopedRows<std::string_view> variables_;
    static constexpr std::uint32_t kField = 4;
    bool read_ = false;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_JAVA_SWITCH_HPP
