// Lua, Luau: what `require` gives is what the module's file returns. `return Till` hands on the
// table that the file calls so, `return require("real")` and `local Real = require("real")` with
// `return Real` that of another file; and any file may add functions to the table it was given,
// which has them once that file has run.
// The files of a project call many tables by one name (`M`), so the name alone proves nothing.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_LUA_MODULES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_LUA_MODULES_HPP

#include "lookup.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

bool speaks_lua(std::string_view language) noexcept;

/// The variable that the file returns, whose table `require` gives; empty where it returns anything
/// else.
std::string_view returned_table(const extract::FileFacts& facts);

/// Import `i` is what the file returns under the name it gave it: all that its module has.
bool returns_import(const extract::FileFacts& facts, std::uint32_t i);

/// The tables that the file has from other modules and adds functions to, a line each: the name,
/// `\x1f`, the module.
std::vector<std::string> added_to(const extract::FileFacts& facts);

/// What the file of `lookup`, which outlives it, has from the modules it requires.
class LuaModules {
public:
    explicit LuaModules(Lookup& lookup) : in_(lookup) {}

    /// Member `name` of the module that `files` are, known here as `receiver`. `found`: what those
    /// have by that name, of whichever table.
    Outcome member(std::span<const FileId> files, std::string_view receiver, std::string_view name,
                   extract::RefContext context, Outcome found);

    /// `target`, a function of a table that its file calls `table`, is one of what an import of
    /// this file gives it as `table`: that file has it from the same module, or the module returns
    /// a global, and it has run.
    bool added(SymRef target, Sid table, std::uint32_t enclosing);

private:
    /// `file` has run before what stands in `enclosing`, where the lookup is: it is this one, or a
    /// `require` in view says so. One of another file may say it too, which nobody asks.
    bool ran(FileId file, std::uint32_t enclosing) const;
    /// The members `name` of the tables that `files` return.
    std::vector<SymRef> of_returned(std::span<const FileId> files, Sid name,
                                    extract::RefContext context);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LUA_MODULES_HPP
