#include "lua_modules.hpp"

#include "imports.hpp"
#include "records.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using graph::Provenance;

/// NamespaceAliases::name of what a file returns: the word itself, which names nothing else.
constexpr std::string_view kReturned = "return";

/// `Till` of a `Till.open`, `Till.Row` of a `Till.Row.open`; empty for a function of no table.
std::string_view table_of(const extract::FileFacts& facts, std::uint32_t def) {
    const auto whole = facts.str(facts.defs.qualified_name[def]);
    const auto name = facts.defs.name[def].length;
    return whole.size() > name ? whole.substr(0, whole.size() - name - 1) : std::string_view{};
}

/// The file has a variable `table` that no other file sees.
bool keeps_table(const FileRecord& record, Sid table) {
    const auto& visibility = record.surface().defs.visibility;
    return !record.bound.find(table).empty() ||
           std::ranges::any_of(record.by_name.find(table), [&](std::uint32_t row) {
               return visibility[row] == extract::Visibility::file;
           });
}

} // namespace

bool speaks_lua(std::string_view language) noexcept {
    return language == "lua" || language == "luau";
}

std::string_view returned_table(const extract::FileFacts& facts) {
    const auto& aliases = *facts.namespace_aliases;
    return speaks_lua(facts.language) && aliases.size() == 1 ? facts.str(aliases.target.front())
                                                             : std::string_view{};
}

bool returns_import(const extract::FileFacts& facts, std::uint32_t i) {
    const auto table = returned_table(facts);
    const auto& im = facts.imports;
    for (auto k = im.first_bound[i]; !table.empty() && k < im.first_bound[i] + im.bound_count[i];
         ++k) {
        // One in a function or a block ends there, and the last statement does not see it.
        if (facts.str(im.bound_names[k]) == table && im.bound_visible[k].end == extract::kNone) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> added_to(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    if (!speaks_lua(facts.language) || im.bound_names.empty()) {
        return out;
    }
    std::vector<std::string_view> tables;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (const auto table = table_of(facts, d); !table.empty()) {
            tables.push_back(table);
        }
    }
    std::ranges::sort(tables);
    for (std::uint32_t k = 0; k < im.bound_names.size(); ++k) {
        if (const auto name = facts.str(im.bound_names[k]);
            std::ranges::binary_search(tables, name)) {
            out.push_back(std::string(name) + '\x1f' +
                          std::string(facts.str(im.spec[import_of(im, k)])));
        }
    }
    return out;
}

std::vector<SymRef> LuaModules::of_returned(std::span<const FileId> files, Sid name,
                                            extract::RefContext context) {
    std::vector<SymRef> found;
    std::vector<FileId> left(files.begin(), files.end());
    FlatSet<FileId> seen; // modules may return each other; empty until one returns another
    for (std::size_t at = 0; at < left.size(); ++at) {
        const auto file = left[at];
        const auto& there = in_.rec(file);
        if (!there.live) {
            continue;
        }
        const auto& facts = there.surface();
        const auto table = returned_table(facts);
        const auto before = found.size();
        for (const auto row : there.exports.find(name)) {
            ++in_.ws_.candidates_examined;
            if (!table.empty() && table_of(facts, row) == table &&
                accepts(context, facts.defs.kind[row])) {
                found.push_back({file, row});
            }
        }
        for (const auto i : there.star_exports) {
            if (found.size() != before) {
                break; // what it adds itself is nearer
            }
            if (seen.empty()) {
                seen.insert(left.begin(), left.end());
            }
            for (const auto next : in_.leads_to(file, i)) {
                if (seen.insert(next).second) {
                    left.push_back(next);
                }
            }
        }
    }
    return found;
}

Outcome LuaModules::member(std::span<const FileId> files, std::string_view receiver,
                           std::string_view name, extract::RefContext context, Outcome found) {
    in_.consult(kReturned);
    if (auto own = of_returned(files, in_.consult(name), context); !own.empty()) {
        return Outcome::of(std::move(own), Provenance::resolved);
    }
    // `return make(Till)`, or nothing returned: that `require` gives the table of any of them is a
    // guess, `Till`'s first where that is what this file calls the module too.
    const auto called = [&](SymRef t) {
        return t.def == extract::kNone ? std::string_view{}
                                       : table_of(in_.rec(t.file).surface(), t.def);
    };
    std::vector<SymRef> own;
    std::ranges::copy_if(found.targets, std::back_inserter(own), [&](SymRef t) {
        return called(t) == receiver && returned_table(in_.rec(t.file).surface()).empty();
    });
    if (!own.empty()) {
        found = Outcome::of(std::move(own), Provenance::resolved);
    }
    // One of no table is there where its file puts it into one: else `Kit.plain()` calls nothing.
    const auto handed = [&](SymRef t) {
        const auto& defs = in_.rec(t.file).surface().defs;
        const auto kind = defs.kind[t.def];
        return (defs.modifiers[t.def] & extract::modifier::handed) != 0 ||
               !(extract::callable(kind) || extract::holds_value(kind));
    };
    found.demote_if(
        [&](SymRef t) { return !called(t).empty() || (t.def != extract::kNone && !handed(t)); });
    return found;
}

bool LuaModules::ran(FileId file, std::uint32_t enclosing) const {
    if (file == in_.file_) {
        return true;
    }
    const auto at = in_.place(enclosing);
    const auto& facts = in_.facts_.imports;
    const auto& imports = in_.self_.imports;
    for (std::size_t i = 0; i < imports.size(); ++i) {
        // One that binds no name is seen by the whole file, and says apart whether a block holds
        // it: not which, so nothing is known to come after it there.
        const bool in_block = (facts.conditional[i] & extract::Imports::kInBlock) != 0;
        const auto after = !facts.visible[i].empty() || in_block
                               ? facts.visible[i]
                               : extract::Span{facts.range[i].bytes.begin, extract::kNone};
        const auto& targets = imports[i].targets;
        if (after.begin <= at && at < after.end &&
            std::ranges::find(targets, file) != targets.end()) {
            return true;
        }
    }
    return false;
}

bool LuaModules::added(SymRef target, Sid table, std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(table, enclosing, held);
    if (rows.empty()) {
        return !in_.unimported(target);
    }
    if (target.def == extract::kNone || !ran(target.file, enclosing)) {
        return false;
    }
    const auto& there = in_.rec(target.file);
    std::vector<FileId> modules;
    for (const auto row : rows) {
        const auto& targets = in_.self_.imports[row].targets;
        modules.insert(modules.end(), targets.begin(), targets.end());
    }
    const auto bound = there.bound.find(table);
    const auto leads = [&](std::uint32_t k) {
        const auto& given = in_.leads_to(target.file, import_of(there.surface().imports, k));
        return std::ranges::any_of(given, [&](FileId module) {
            return std::ranges::find(modules, module) != modules.end();
        });
    };
    // One that takes the name anew, `local Kit = require('kat')`, may be what `target` is put into.
    if (!bound.empty() && std::ranges::all_of(bound, leads)) {
        return true;
    }
    // A global table, which only the files of Lua share.
    const auto name = in_.ws_.strings.str(table);
    return in_.self_.language == "lua" && !keeps_table(there, table) && !modules.empty() &&
           std::ranges::all_of(modules, [&](FileId module) {
               const auto& m = in_.rec(module);
               return returned_table(m.surface()) == name && !keeps_table(m, table);
           });
}

} // namespace ulsp::analysis::resolve
