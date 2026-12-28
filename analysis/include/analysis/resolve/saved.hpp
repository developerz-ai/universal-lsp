// A workspace that was resolved before, read where a cache keeps it: one file, one name at a
// time. A change of one file is about that file, the names it defines and whoever asked for
// them; what the resolver holds of every other file is what is written here, and nothing is
// built of it until a lookup comes by (Resolver::attach).
#ifndef ULSP_ANALYSIS_RESOLVE_SAVED_HPP
#define ULSP_ANALYSIS_RESOLVE_SAVED_HPP

#include "analysis/resolve/facts_source.hpp"
#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class Saved {
public:
    /// A definition under one of its names, with what of it is written beside the name.
    struct Def {
        SymRef ref;
        extract::DefKind kind = extract::DefKind::function;
        /// Nested in no function or method.
        bool global = false;
        /// modifier::receiver.
        bool extension = false;
        /// A method that an interface declares.
        bool of_interface = false;
    };

    Saved() = default;
    virtual ~Saved() = default;
    Saved(const Saved&) = delete;
    Saved& operator=(const Saved&) = delete;
    Saved(Saved&&) = delete;
    Saved& operator=(Saved&&) = delete;

    /// How many source files: their ids are 0 to that, in the order of their paths.
    virtual FileId files() const = 0;
    virtual std::string_view path(FileId file) const = 0;
    /// Of its facts, which are not read for it.
    virtual std::string_view language(FileId file) const = 0;
    virtual std::shared_ptr<const FactsSource> facts(FileId file) const = 0;
    /// Its last resolution, in these ids.
    virtual FileResolution resolution(FileId file) const = 0;

    /// Whether `file` may have `name`: one its facts have as the name of a definition, of a
    /// reference or of what an import binds. Never false for a file that does.
    virtual bool may_have(FileId file, std::string_view name) const = 0;

    // What of a file is asked for by none of its names. Never false, or 0, for one that has it.

    /// A literal of the file says where constants are autoloaded from (Autoload).
    virtual bool sets_autoload(FileId file) const = 0;
    /// A framework hands on what a function of it gives (extract::provides).
    virtual bool provides(FileId file) const = 0;
    /// package_key() of the package it says it is in.
    virtual std::uint32_t package(FileId file) const = 0;
    /// The same of all else (resolve::found_by_no_name).
    virtual bool found_by_no_name(FileId file) const = 0;

    /// Adds the definitions called `name`, and those whose qualified name it is, by file and row,
    /// but for those that no other file has a name for (extract::confined).
    virtual void add_named(std::string_view name, std::vector<Def>& out) const = 0;
    virtual void add_qualified(std::string_view name, std::vector<Def>& out) const = 0;

    /// Adds the files whose resolution consulted `name`, and those that wait for a file of
    /// `stem` (FileResolution), ascending, each once: two imports of a file may have one stem.
    virtual void add_consulting(std::string_view name, std::vector<FileId>& out) const = 0;
    virtual void add_waiting(std::string_view stem, std::vector<FileId>& out) const = 0;

    /// Adds the files with an import that resolved to `file`, but for itself.
    virtual void add_importers(FileId file, std::vector<FileId>& out) const = 0;

    /// False when none of the first four above has anything under `name`, as a name.
    virtual bool knows(std::string_view name) const = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_SAVED_HPP
