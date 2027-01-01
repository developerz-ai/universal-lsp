// A method that an object or a type is given from outside: `till.open = () => 1` of a script, Lua's
// `function till.open()`, Ruby's `def till.open` and `Till.class_eval { def open }`. It is a
// definition of its own, and runs where the one of the type would: who renames that one, or takes
// it away, is told of it, for no edge ties the two.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_GIVEN_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_GIVEN_HPP

#include "index/name_syntax.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

class FileNames;
struct NameSubject;

class GivenMethods {
public:
    explicit GivenMethods(FileNames& in) : in_(in) {}

    /// Whether the name at `begin` is of a definition that is written as one: by the facts alone.
    bool written(std::uint32_t begin) const { return at(begin).has_value(); }

    /// Whether what that one is given to may be of the type of the method `subject`.
    bool may_be(const NameSubject& subject, std::uint32_t begin) const;

private:
    std::optional<std::uint32_t> at(std::uint32_t begin) const;
    std::optional<GivenTo> given_to(std::uint32_t def, std::uint32_t begin) const;
    bool may_have(const NameSubject& subject, const GivenTo& given, std::uint32_t scope,
                  std::uint32_t at) const;
    /// Whether `name` at `at` is a variable or a parameter: a class that is called so elsewhere is
    /// not meant then.
    bool is_a_variable(std::string_view name, std::uint32_t at) const;
    /// Whether Ruby's constant `name` may have the method `subject`, by the value it is given:
    /// `S = Shape.new`.
    bool constant_may_be(const NameSubject& subject, std::string_view name) const;
    bool value_may_be(const NameSubject& subject, std::string_view value) const;
    /// The same of the variable `name`, by what it is given where it is declared.
    bool made_one(const NameSubject& subject, std::string_view name, std::uint32_t scope,
                  std::uint32_t at) const;

    FileNames& in_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_GIVEN_HPP
