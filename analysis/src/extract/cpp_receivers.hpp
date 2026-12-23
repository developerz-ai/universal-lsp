// The types a C++ file declares and what its members are reached through, read in
// the scope walk (cpp_scopes.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_RECEIVERS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_RECEIVERS_HPP

#include "cpp_locals.hpp"
#include "cpp_types.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CppReceivers {
public:
    explicit CppReceivers(std::string_view source) : source_(source) {}

    /// Fields, functions and variables outside functions: Defs::type.
    void declaration(TSNode node);

    /// `s.f()`, `p->x`, a `field_expression`: Refs::receiver_type.
    void member(TSNode node);

    /// The same for the name at byte `at`, reached through `on` (cpp_types.hpp).
    void member(std::uint32_t at, std::string on) { accessed_.push_back({at, std::move(on)}); }

    /// Tells `locals` what is read here, before its finish().
    void read(CppLocals& locals) const;

    void finish(FileFacts& facts, Interner& intern, const CppLocals& locals) const;

private:
    struct Typed {
        std::uint32_t at; // of the name
        std::string type;
    };

    std::string_view source_;
    std::vector<Typed> declared_;
    std::vector<Typed> accessed_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_RECEIVERS_HPP
