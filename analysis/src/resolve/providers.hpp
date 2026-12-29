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

    /// What a framework hands to every test of the file, asked for by none (kEverywhere), and
    /// the class that has one of its own, kNone for the file. Nothing where it runs no test. In
    /// Ruby what each factory of the file is given by the one it is written in.
    std::vector<std::pair<std::uint32_t, Outcome>> to_all();

private:
    /// Ruby: the factory `name`, which every test has, wherever it stands.
    Outcome factory(std::string_view name);
    std::vector<std::pair<std::uint32_t, Outcome>> built_on() const;
    /// The files here whose providers this one is handed, the nearest first.
    std::vector<FileId> shared_files() const;
    /// Workspace::providers of the family of the file, which asks for them by this.
    ProvidedAs& provided(std::string_view name);
    /// Those of `given` that no import has to show: a setting or a package's metadata loads the
    /// plugin they are of. What stands beside tests, or in another directory's file for its own,
    /// is handed to nobody here.
    const std::vector<SymRef>& of_plugins(ProvidedAs& given) const;
    /// Those of `providers` that the module `file` imports as `name`.
    std::vector<SymRef> imported(FileId file, const ProvidedAs& providers, std::string_view name);
    /// The name `provider` is handed by.
    std::string_view handed_as(SymRef provider) const;
    /// One of a class is for the tests of that class.
    bool of_module(SymRef provider) const;

    Lookup& at_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PROVIDERS_HPP
