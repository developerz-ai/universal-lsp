// What C++ expressions and declarations say of a type, as text the resolver
// evaluates (resolve/cpp_receivers.cpp). No name is looked up here.
//
// A type: `S`, `S*`, `std::vector<S>`: no blanks or `&`; an array is a pointer.
// A declared or explicitly cast C++ receiver can mark the class object `S!` (mutable) or `S~`
// (const), before any stars. Thus `const S*` is `S~*`, but `S* const` is `S!*`.
// No mark means unknown; neither pointer cv nor template argument cv is encoded. In
// particular a library step through a template argument must not assume that it is mutable.
// An expression: a base, then steps, a blank between any two:
//
//   s  ns::s  f()  S{}  this          a variable, a call, a value of type S
//   .m  .m()  .m:0()  *  &  []  each  steps; :0 proves an empty argument list
//   std  std:const                     identity or as_const, only in global std
//   copy  const  pointee-const  cv?    adjust proof after deduction
//
// `s->m().n` is `s * .m:0() .n`, and `std::move(s)` is `s std`. The type
// `std::make_unique<S>` is the one a call of that gives. What has no such form
// is empty: unknown. Kept for a call (Refs::receiver_type), an expression may
// start with `@12 `: its base is looked up that many bytes before the member's
// name, where the variable it stands for is declared.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPES_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

// Spare Arity::shape bits. Neither is set for an unsupported member signature
// (ref qualifier, volatile, explicit object parameter or template constraint).
inline constexpr std::uint8_t kCppMutableObject = 4;
inline constexpr std::uint8_t kCppConstObject = 8;

/// A function declarator's implicit object qualification, before declaration-level
/// template and static checks.
std::uint8_t cpp_object_shape(TSNode declarator, std::string_view source);

/// Whether `struct S` is `S` (C++), or another name (C): `struct:S`, extract::kTag.
enum class Tags : std::uint8_t { dropped, apart };

/// Normalized lookup spelling, never with receiver qualification marks.
std::string cpp_type_text(std::string_view written, Tags tags = Tags::dropped);

std::string cpp_expression(TSNode node, std::string_view source);

/// What calling a member of `field_expression` is called on: `s` in `s.f`, the
/// expression `s *` in `s->f`.
std::string cpp_receiver(TSNode field_expression, std::string_view source);

/// The first byte of the name `declarator` declares, and its type as an
/// expression: `S!*{}` for `S* p`, `f() copy` for `auto x = f()`.
struct CppDeclared {
    TSNode name{};
    std::string type;
    /// The byte the names in `type` are looked up from.
    std::uint32_t at = 0;
    /// A function's: `type` is what it returns.
    bool function = false;
};

/// `type`: the declaration's `type` field, or null. C tags keep the unmarked spelling.
CppDeclared cpp_declared(TSNode type, TSNode declarator, std::string_view source,
                         Tags tags = Tags::dropped);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPES_HPP
