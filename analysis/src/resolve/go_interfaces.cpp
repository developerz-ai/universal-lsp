// Go: a type implements an interface by having its methods, whoever wrote either and without a
// word of it. Proven where the type has every method of the interface with the same parameters
// and results, each named type told apart by its package. Then a method of the type overrides
// the interface's of its name.
#include "overrides.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <tuple>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;

namespace {

/// Interfaces with a method of one name that a type is asked about. Kubernetes has some 80
/// with a `String()`; past this many, none is.
constexpr std::size_t kMostInterfaces = 256;

bool word(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return c == '_' || byte >= 0x80 || std::isalnum(byte) != 0;
}

/// What Go names itself, a word of a type (`chan`, `map`) too.
bool built_in(std::string_view name) {
    static constexpr auto kNames = std::to_array<std::string_view>(
        {"any",   "bool",    "byte",      "chan",   "comparable", "complex128", "complex64",
         "error", "float32", "float64",   "func",   "int",        "int16",      "int32",
         "int64", "int8",    "interface", "map",    "rune",       "string",     "struct",
         "uint",  "uint16",  "uint32",    "uint64", "uint8",      "uintptr"});
    return std::ranges::find(kNames, name) != kNames.end();
}

/// Takes the next of `(int,func(a,b))` off `list`, which starts behind `(` or `,`.
std::string_view take(std::string_view& list) {
    int depth = 0;
    std::size_t i = 0;
    for (; i < list.size() && (depth != 0 || (list[i] != ',' && list[i] != ')')); ++i) {
        depth += list[i] == '(' || list[i] == '[' || list[i] == '{' ? 1 : 0;
        depth -= list[i] == ')' || list[i] == ']' || list[i] == '}' ? 1 : 0;
    }
    const auto first = list.substr(0, i);
    list.remove_prefix(i);
    return first;
}

} // namespace

void Overrides::go(std::uint32_t def) {
    const auto& defs = facts_.defs;
    if (defs.kind[def] != DefKind::method || defs.parent[def] != kNone) {
        return; // an interface's own: no type has it
    }
    lookup_.consulted_.insert(self_.def_name[def]);
    const auto asked = ws_.names.interface_methods(self_.family, self_.def_name[def]);
    const auto qualified = facts_.str(defs.qualified_name[def]);
    const auto dot = qualified.rfind('.');
    if (asked.empty() || asked.size() > kMostInterfaces || dot == std::string_view::npos) {
        return;
    }
    const GoType type{.name = std::string(qualified.substr(0, dot)),
                      .directory = paths::dirname(ws_.files.path(file_))};
    lookup_.consult(type.name); // what it embeds
    for (const auto method : asked) {
        ws_.candidates_examined.step();
        const SymRef interface{method.file, rec(method.file).surface().defs.parent[method.def]};
        const auto here = go_same({file_, def}, method);
        const auto has = here == Tri::no ? Tri::no : go_has(type, interface);
        if (has != Tri::no) {
            edge(def, method, tri_min(here, has) == Tri::yes);
        }
    }
}

Tri Overrides::go_has(const GoType& type, SymRef interface) {
    // `no` for one that embeds itself, which Go refuses.
    const auto [at, fresh] =
        go_has_.try_emplace({type.name, interface.file, interface.def}, Tri::no);
    if (!fresh) {
        return at->second;
    }
    const auto& record = rec(interface.file);
    const auto& defs = record.surface().defs;
    lookup_.consulted_.insert(record.def_name[interface.def]); // a method more changes it
    auto has = Tri::yes;
    const auto end = defs.range[interface.def].bytes.end;
    for (auto row = interface.def + 1;
         row < defs.size() && defs.range[row].bytes.begin < end && has != Tri::no; ++row) {
        if (defs.parent[row] == interface.def && defs.kind[row] == DefKind::method) {
            has = tri_min(has, go_method(type, {interface.file, row}));
        }
    }
    const auto& embedded = bases(interface);
    for (auto each = embedded.classes.begin(); each != embedded.classes.end() && has != Tri::no;
         ++each) {
        has = tri_min(has, go_has(type, *each));
    }
    if (!embedded.every) { // `error`, `fmt.Stringer`: what they ask for is not here
        has = tri_min(has, Tri::maybe);
    }
    return go_has_[{type.name, interface.file, interface.def}] = has;
}

/// Whether `type` has the method `wanted` of an interface, its own or an embedded type's. A
/// package has one of each for every platform (`fd_linux.go`, `fd_windows.go`): all are asked,
/// and where they differ it is a guess, whichever file came first.
Tri Overrides::go_method(const GoType& type, SymRef wanted) {
    ws_.candidates_examined.step();
    const auto& there = rec(wanted.file);
    const auto name = there.surface().str(there.surface().defs.name[wanted.def]);
    lookup_.consulted_.insert(there.def_name[wanted.def]);
    const auto in_package = [&](SymRef each) {
        return paths::dirname(ws_.files.path(each.file)) == type.directory;
    };
    std::optional<Tri> has;
    const auto also = [&has](Tri one) { has = has.value_or(one) == one ? one : Tri::maybe; };
    if (const auto qname = ws_.strings.find(type.name + "." + std::string(name))) {
        for (const auto& e : ws_.names.by_qname(*qname)) {
            ws_.candidates_examined.step();
            if (e.family == self_.family && e.kind == DefKind::method && in_package(e.ref)) {
                also(go_same(e.ref, wanted));
            }
        }
    }
    const auto sid = ws_.strings.find(type.name);
    if (has || !sid) {
        return has.value_or(Tri::no);
    }
    for (const auto& e : ws_.names.by_qname(*sid)) {
        ws_.candidates_examined.step();
        if (e.family != self_.family || !extract::names_type(e.kind) || !in_package(e.ref)) {
            continue;
        }
        const auto promoted = lookup_.find_member(e.ref, name, extract::RefContext::call, 0);
        also(!promoted               ? Tri::maybe // an embedded type is not here
             : promoted->size() == 1 ? go_same(promoted->front(), wanted)
                                     : Tri::no);
    }
    return has.value_or(Tri::no);
}

Tri Overrides::go_same(SymRef own, SymRef wanted) {
    const auto& mine = rec(own.file).surface();
    const auto& its = rec(wanted.file).surface();
    const auto name = its.str(its.defs.name[wanted.def]);
    if (!name.empty() && std::islower(static_cast<unsigned char>(name.front())) != 0 &&
        paths::dirname(ws_.files.path(own.file)) != paths::dirname(ws_.files.path(wanted.file))) {
        return Tri::no; // each package has its own `close`
    }
    auto left = mine.parameters_of(own.def);
    auto right = its.parameters_of(wanted.def);
    if (left.empty() || right.empty()) {
        return Tri::maybe;
    }
    auto same = Tri::yes;
    while (!left.empty() && !right.empty()) {
        // `(`, `,` or `)`: as many parameters, and as many results.
        if (left.front() != right.front()) {
            return Tri::no;
        }
        const bool closed = left.front() == ')';
        left.remove_prefix(1);
        right.remove_prefix(1);
        if (closed) {
            continue;
        }
        const auto a = take(left);
        const auto b = take(right);
        if (a.empty() != b.empty()) {
            return Tri::no;
        }
        bool sure = true;
        if (go_spelled(own.file, a, sure) != go_spelled(wanted.file, b, sure)) {
            if (built_in(a) && built_in(b)) {
                return Tri::no;
            }
            sure = false; // an alias, `any` in one and a type parameter in the other
        }
        same = sure ? same : Tri::maybe;
    }
    return left.empty() && right.empty() ? same : Tri::no;
}

std::string Overrides::go_spelled(FileId file, std::string_view type, bool& sure) {
    const auto& record = rec(file);
    std::string out;
    for (std::size_t i = 0; i < type.size();) {
        if (!word(type[i])) {
            out += type[i++];
            continue;
        }
        auto end = i;
        while (end < type.size() && word(type[end])) {
            ++end;
        }
        const auto name = type.substr(i, end - i);
        const bool qualifier =
            end < type.size() && type[end] == '.' && !type.substr(end).starts_with("...");
        const bool qualified = i > 0 && type[i - 1] == '.' && !type.substr(0, i).ends_with("...");
        i = end;
        if (qualifier) {
            const auto rows = record.imports_by_name.find(lookup_.consult(name));
            if (rows.size() != 1) {
                sure = false;
                continue;
            }
            const auto& import = record.imports[rows.front()];
            out += import.targets.empty()
                       ? record.surface().str(record.surface().imports.spec[rows.front()])
                       : paths::dirname(ws_.files.path(import.targets.front()));
        } else if (qualified || built_in(name) ||
                   std::isdigit(static_cast<unsigned char>(name.front())) != 0) {
            out += name == "any" ? std::string_view{"interface{}"} : name;
        } else {
            // A name of one letter is a type parameter's: whose, is said elsewhere.
            sure = sure && name.size() > 1;
            out += paths::dirname(ws_.files.path(file));
            out += '.';
            out += name;
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
