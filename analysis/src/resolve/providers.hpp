// The functions whose result a test framework hands to whoever names them (`@provider`).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PROVIDERS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PROVIDERS_HPP

#include "lookup.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// Those that the file of a Lookup is handed.
class Providers {
public:
    explicit Providers(Lookup& at) : at_(at) {}

    /// What `enclosing` is handed under `name`.
    Outcome handed(std::string_view name, std::uint32_t enclosing);

    /// What every test of the file is, and the class that has one alone, kNone for the file.
    std::vector<std::pair<std::uint32_t, SymRef>> to_all();

private:
    /// The files here whose providers this one is handed, the nearest first.
    std::vector<FileId> shared_files() const;
    /// What the functions are called themselves, whatever they are handed as, each once.
    std::vector<std::string_view> own_names(std::span<const SymRef> providers) const;
    /// Those of `providers` that the module `file` imports as `name`.
    std::vector<SymRef> imported(FileId file, std::span<const SymRef> providers,
                                 std::string_view name);
    /// One of a class is for the tests of that class.
    bool of_module(SymRef provider) const;

    Lookup& at_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PROVIDERS_HPP
