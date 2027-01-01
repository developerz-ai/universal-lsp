#include "member_writes.hpp"

#include "analysis/extract/python_cls.hpp"
#include "analysis/extract/type_hints.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::RefContext;

/// The language a file's code writes members in: a page's script is JavaScript.
std::string_view speech(std::string_view language) {
    constexpr std::array<std::string_view, 7> scripts{"typescript", "tsx",    "javascript", "html",
                                                      "vue",        "svelte", "astro"};
    return std::ranges::find(scripts, language) != scripts.end() ? "js" : program_of(language);
}

/// The row of the class whose instance `self` or `this` is at reference `r`, or that
/// `self.__class__` is, whose receiver is said without the `self` (lexical_hints.cpp); or kNone.
std::uint32_t own_class(const extract::FileFacts& facts, std::string_view receiver,
                        std::uint32_t r) {
    const auto& defs = facts.defs;
    auto d = facts.refs.enclosing[r];
    if (receiver == "this") { // of a function in a method it may be another object
        d = d == kNone ? d : defs.parent[d];
        return d != kNone && extract::names_type(defs.kind[d]) ? d : kNone;
    }
    if (receiver == extract::kCls && facts.language == "python") {
        return extract::class_of_cls(facts, d);
    }
    if (receiver != "self" && receiver != extract::kOwnAttribute && receiver != "__class__") {
        return kNone;
    }
    while (d != kNone && !extract::names_type(defs.kind[d])) {
        d = defs.parent[d];
    }
    return d;
}

/// Python: whose members a file may write by a name that it imports, `till.api = other`.
class Imported {
public:
    Imported(StringPool& strings, const FileRecord& record)
        : strings_(strings), record_(record), facts_(record.surface()) {
        const auto& facts = facts_;
        const auto& im = facts.imports;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
                const auto bound = facts.str(im.bound_names[k]);
                const auto exported = facts.str(im.exported_names[k]);
                const auto head = bound.substr(0, bound.find('.'));
                if (head == bound && !exported.empty()) {
                    named_[head].push_back({.name = exported, .taken = true});
                } else { // `import shop.till`, `import shop as till`
                    const auto spec = last_name(facts.str(im.spec[i]));
                    named_[head].push_back({.name = head == bound ? spec : head});
                }
            }
        }
    }

    /// The modules that row `r` may write a variable of (MemberWrite::on). An import names one,
    /// `import_module()` and `sys.modules` give any. A parameter, an element or an attribute that
    /// nothing says is a module is taken for none (docs/analysis/known-limits.md).
    std::vector<Sid> modules(std::uint32_t r) const {
        const auto on = facts_.str(facts_.refs.receiver[r]);
        std::vector<Sid> out;
        for (const auto& each : bound_by(on)) { // `shop.till.api = other` is of `till`
            out.push_back(
                module(on.find('.') == std::string_view::npos ? each.name : last_name(on)));
        }
        const auto path = extract::held(facts_.str(facts_.refs.receiver_type[r])).type;
        const auto maker = last_name(path);
        constexpr std::array<std::string_view, 5> makers{
            "import_module", "__import__", "ModuleType", "module_from_spec", "importorskip"};
        if (path.starts_with("sys . modules ") ||
            std::ranges::find(makers, maker.substr(0, maker.find("()"))) != makers.end()) {
            out.push_back(MemberWrite::any);
        } else if (path.find(" . ") == path.find(' ') && maker != path &&
                   path.find_first_of(")'") == std::string_view::npos) {
            out.push_back(module(maker)); // `x = shop.till`
        }
        return out;
    }

    /// The class, the object or the function that gives it, by its own name, that row `r` writes a
    /// member of as far as this file says it: `x: Box`, `x = Box()`, an imported `box`.
    /// MemberWrite::object with it where it may be no class, or alone where nobody says what it is,
    /// and MemberWrite::some_class of a class that nobody names.
    std::vector<Sid> things(std::uint32_t r) const {
        const auto on = facts_.str(facts_.refs.receiver[r]);
        const auto name = named_thing(r, on);
        std::vector<Sid> out;
        if (facts_.refs.receiver_via[r] != extract::TypeVia::type || name.empty() ||
            names_no_class(name)) {
            out.push_back(MemberWrite::object);
        }
        // A decorator's `cls`, or what `__set_name__` is given; `type(x)`, `x.__class__`.
        if (name == "type" || on == extract::kClassOfIt || on.ends_with(".__class__") ||
            (name.empty() && on == extract::kCls)) {
            out.push_back(MemberWrite::some_class);
        }
        if (name.empty()) {
            return out;
        }
        const auto all = bound_by(name);
        if (const auto own = name.substr(name.find_last_of(" .:") + 1); own != name) {
            out.push_back(strings_.intern(own)); // `shop.Box`
        } else if (all.empty()) {
            out.push_back(strings_.intern(name));
        }
        for (const auto& each : all) {
            if (each.taken && name.find_first_of(" .:") == std::string_view::npos) {
                out.push_back(strings_.intern(each.name));
            }
        }
        return out;
    }

private:
    struct Bound {
        std::string_view name;
        bool taken = false; // out of a module, and no module as a whole
    };

    /// What things() is about, as this file spells it; empty where nothing names it.
    std::string_view named_thing(std::uint32_t r, std::string_view on) const {
        const auto type = extract::held(facts_.str(facts_.refs.receiver_type[r])).type;
        switch (facts_.refs.receiver_via[r]) {
        case extract::TypeVia::type:
            return type == extract::kUndecided ? std::string_view{}
                                               : extract::wrapped(extract::untagged(type)).type;
        case extract::TypeVia::call_result:
            return type;
        case extract::TypeVia::member_path: {
            // `Box . __new__()~.`, what a class held makes; `shop . box`, `shop . make()`.
            auto path = type.substr(0, type.find(" . __new__()~"));
            path.remove_suffix(path.ends_with("()") ? 2 : 0);
            const auto after = path.find(' ');
            const bool plain =
                path.find_first_of("(<~'") == std::string_view::npos &&
                (after == std::string_view::npos ||
                 (path.substr(after).starts_with(" . ") && path.find(' ', after + 3) == path.npos));
            return plain ? path : std::string_view{};
        }
        case extract::TypeVia::none:
            break;
        }
        const bool ours = !bound_by(on).empty() || !bound_by("*").empty(); // a star's `Box`
        return ours && on != extract::kCls ? on : std::string_view{};
    }

    /// Whether an annotation leaves open what the object is: `typing.Any`, whatever an import calls
    /// it, or a name that the file gives a value, `T = TypeVar("T")`, `Some = Union[Box, Till]`,
    /// `type Some = Box | Till`.
    bool names_no_class(std::string_view name) const {
        const auto open = [](std::string_view own) { return own == "Any" || own == "object"; };
        const auto& defs = facts_.defs;
        return open(last_name(name)) ||
               std::ranges::any_of(
                   bound_by(name),
                   [&](const Bound& each) { return each.taken && open(each.name); }) ||
               std::ranges::any_of(record_.by_name.find(strings_.intern(name)), [&](auto d) {
                   const auto kind = defs.kind[d];
                   return defs.parent[d] == kNone &&
                          (extract::holds_value(kind) || kind == extract::DefKind::type);
               });
    }

    static std::string_view last_name(std::string_view path) {
        return path.substr(path.find_last_of(" .") + 1); // npos + 1 is 0
    }

    Sid module(std::string_view name) const {
        return MemberWrite::of_module(strings_.intern(name));
    }

    std::span<const Bound> bound_by(std::string_view path) const {
        const auto known = named_.find(path.substr(0, path.find('.')));
        return known == named_.end() ? std::span<const Bound>{} : std::span(known->second);
    }

    StringPool& strings_;
    const FileRecord& record_;
    const extract::FileFacts& facts_;
    /// By the first name an import binds.
    FlatMap<std::string_view, std::vector<Bound>> named_;
};

/// The name of the class of this file whose instance row `r` writes a member of. Else
/// MemberWrite::any, or in Python nothing: Imported knows more.
std::optional<Sid> whose(StringPool& strings, const FileRecord& record, std::uint32_t r) {
    const auto& facts = record.surface();
    if (record.language == "lua") {
        // `api = other`, `_G.api = other`; no `class` says what any other object is.
        const auto on = facts.str(facts.refs.receiver[r]);
        return on.empty() || on == kLuaGlobals ? strings.intern(kLuaGlobals) : MemberWrite::any;
    }
    if (const auto own = own_class(facts, facts.str(facts.refs.receiver[r]), r); own != kNone) {
        return strings.intern(facts.str(facts.defs.name[own]));
    }
    const bool python = speech(record.language) == "python";
    const auto unknown = python ? std::nullopt : std::optional(MemberWrite::any);
    // `box = Box(); box.api = other`, of a class this file defines: no alias of another's.
    const auto type = facts.str(facts.refs.receiver_type[r]);
    if (facts.refs.receiver_via[r] != extract::TypeVia::type || type.empty() ||
        (!python && !extract::held(type).members.empty())) {
        return unknown;
    }
    const auto whole = extract::wrapped(extract::untagged(extract::held(type).type)).type;
    const auto name = strings.intern(whole.substr(whole.find_last_of(".:") + 1)); // npos + 1 is 0
    const auto rows = record.by_name.find(name);
    const bool here = std::ranges::any_of(rows, [&](std::uint32_t d) {
        const auto kind = facts.defs.kind[d];
        return extract::names_type(kind) && !(python && kind == extract::DefKind::type);
    });
    return here ? std::optional(name) : unknown;
}

template <class T>
void sort_once(std::vector<T>& rows) {
    std::ranges::sort(rows);
    const auto again = std::ranges::unique(rows);
    rows.erase(again.begin(), again.end());
}

template <class Row>
void drop(MemberWrites::Table<Row>& table, Sid key, FileId file) {
    const auto it = table.find(key);
    if (it == table.end()) {
        return; // its last row went with another of the file's
    }
    it->second.erase_if([file](const Row& row) { return row.file == file; });
    if (it->second.empty()) {
        table.erase(it);
    }
}

template <class Row>
std::span<const Row> rows_of(const MemberWrites::Table<Row>& table, Sid key) {
    const auto it = table.find(key);
    return it == table.end() ? std::span<const Row>{} : it->second.rows();
}

} // namespace

bool writes_member(const extract::FileFacts& facts, std::uint32_t r) {
    const auto& refs = facts.refs;
    return refs.context[r] == RefContext::write &&
           facts.str(refs.receiver[r]) != extract::kObjectOfKey && // a new object, nobody's yet
           (refs.receiver[r].length != 0 || facts.language == "lua") && // a global of every file
           writes_from_anywhere(facts.language);
}

bool writes_from_anywhere(std::string_view language) {
    const auto spoken = speech(language);
    return spoken == "python" || spoken == "js" || spoken == "lua" || spoken == "ruby";
}

Sid speech_of(StringPool& strings, const FileRecord& record) {
    return strings.intern(speech(record.language));
}

std::vector<MemberWrite> member_writes(StringPool& strings, const FileRecord& record) {
    std::vector<MemberWrite> out;
    if (!writes_from_anywhere(record.language)) {
        return out;
    }
    const auto& facts = record.surface();
    std::optional<Imported> imported;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (!writes_member(facts, r)) {
            continue;
        }
        const auto member = strings.intern(facts.str(facts.refs.name[r]));
        if (const auto on = whose(strings, record, r)) {
            out.push_back({.member = member, .on = *on});
            continue;
        }
        if (!imported) {
            imported.emplace(strings, record);
        }
        for (const auto& all : {imported->modules(r), imported->things(r)}) {
            for (const auto on : all) {
                out.push_back({.member = member, .on = on});
            }
        }
    }
    sort_once(out);
    return out;
}

std::vector<ClassBase> class_bases(StringPool& strings, const FileRecord& record) {
    std::vector<ClassBase> out;
    if (!writes_from_anywhere(record.language)) {
        return out;
    }
    const auto& facts = record.surface();
    const auto& im = facts.imports;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] != RefContext::inherit) {
            continue;
        }
        const auto owner = facts.refs.enclosing[r];
        const auto klass = owner != kNone              ? facts.str(facts.defs.name[owner])
                           : record.language == "ruby" ? ruby_holder(facts, r)
                                                       : std::string_view{};
        if (klass.empty()) {
            continue;
        }
        auto base = facts.str(facts.refs.name[r]);
        const auto under = strings.intern(klass);
        out.push_back({.klass = under, .base = strings.intern(base)});
        // `from a import Box as Base`: both, where two imports bind the name.
        for (const auto at : record.bound.find(strings.intern(base))) {
            if (const auto exported = facts.str(im.exported_names[at]);
                !exported.empty() && exported != base && exported != kDefaultExport &&
                exported != extract::kWholeModule) {
                out.push_back({.klass = under, .base = strings.intern(exported)});
            }
        }
    }
    sort_once(out);
    return out;
}

void MemberWrites::add(FileId file, const FileRecord& record) {
    for (const auto& w : record.member_writes) {
        writers_[w.member].push_back({.file = file, .on = w.on});
    }
    for (const auto& b : record.class_bases) {
        bases_[b.klass].push_back({.file = file, .name = b.base});
        heirs_[b.base].push_back({.file = file, .name = b.klass});
    }
}

void MemberWrites::remove(FileId file, const FileRecord& record) {
    for (const auto& w : record.member_writes) {
        drop(writers_, w.member, file);
    }
    for (const auto& b : record.class_bases) {
        drop(bases_, b.klass, file);
        drop(heirs_, b.base, file);
    }
}

std::span<const MemberWrites::Writer> MemberWrites::writers(Sid member) const {
    return rows_of(writers_, member);
}

std::span<const MemberWrites::Kin> MemberWrites::bases(Sid klass) const {
    return rows_of(bases_, klass);
}

std::span<const MemberWrites::Kin> MemberWrites::heirs(Sid base) const {
    return rows_of(heirs_, base);
}

} // namespace ulsp::analysis::resolve
