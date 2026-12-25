#include "member_writes.hpp"

#include "analysis/extract/type_hints.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <optional>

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

/// Lua's table of the global names, which types/rebinds.cpp says one is a member of.
constexpr std::string_view kLuaGlobals = "_G";

/// The row of the class whose instance `self` or `this` is at reference `r`, or kNone.
std::uint32_t own_class(const extract::FileFacts& facts, std::string_view receiver,
                        std::uint32_t r) {
    const auto& defs = facts.defs;
    auto d = facts.refs.enclosing[r];
    if (receiver == "this") { // of a function in a method it may be another object
        d = d == kNone ? d : defs.parent[d];
        return d != kNone && extract::names_type(defs.kind[d]) ? d : kNone;
    }
    if (receiver != "self" && receiver != "cls" && receiver != extract::kOwnAttribute) {
        return kNone;
    }
    while (d != kNone && !extract::names_type(defs.kind[d])) {
        d = defs.parent[d];
    }
    return d;
}

/// The name of the class whose instance row `r` writes a member of, or MemberWrite::any.
Sid written_on(StringPool& strings, const FileRecord& record, std::uint32_t r) {
    const auto& facts = record.surface();
    if (record.language == "lua") {
        // `api = other`, `_G.api = other`; no `class` says what any other object is.
        const auto on = facts.str(facts.refs.receiver[r]);
        return on.empty() || on == kLuaGlobals ? strings.intern(kLuaGlobals) : MemberWrite::any;
    }
    if (const auto own = own_class(facts, facts.str(facts.refs.receiver[r]), r); own != kNone) {
        return strings.intern(facts.str(facts.defs.name[own]));
    }
    // `box = Box(); box.api = other`, of a class this file defines: no alias of another's.
    const auto type = facts.str(facts.refs.receiver_type[r]);
    if (facts.refs.receiver_via[r] != extract::TypeVia::type || type.empty() ||
        !extract::held(type).members.empty()) {
        return MemberWrite::any;
    }
    const auto whole = extract::wrapped(extract::untagged(type)).type;
    const auto name = strings.intern(whole.substr(whole.find_last_of(".:") + 1)); // npos + 1 is 0
    const auto rows = record.by_name.find(name);
    const bool here = std::ranges::any_of(
        rows, [&](std::uint32_t d) { return extract::names_type(facts.defs.kind[d]); });
    return here ? name : MemberWrite::any;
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

/// The classes that may have an instance in common with one, by name.
class Relations {
public:
    Relations(Workspace& ws, Sid family, Sid klass, std::vector<Sid>& asked)
        : ws_(ws), family_(family), asked_(asked) {
        below_ = reached({klass}, [&](Sid name) { return ws_.member_writes.heirs(name); });
        above_ = reached({klass}, [&](Sid name) { return ws_.member_writes.bases(name); });
        shared_ = reached(std::vector<Sid>(below_.begin(), below_.end()),
                          [&](Sid name) { return ws_.member_writes.bases(name); });
        for (const auto name : shared_) {
            unclear_ = unclear_ || another_name(name);
        }
        above_.erase(klass);
    }

    /// An instance of the class may be one of `other` too.
    bool share(Sid other) {
        if (unclear_ || shared_.contains(other)) {
            return true;
        }
        const auto up = reached({other}, [&](Sid name) { return ws_.member_writes.bases(name); });
        return unclear_ || std::ranges::any_of(up, [&](Sid name) { return another_name(name); });
    }

    bool in_doubt() const { return unclear_; }

    /// `other` is a base of the class, which gives a member again what `other` gave it.
    bool below(Sid other) const { return above_.contains(other); }

private:
    template <class Next>
    FlatSet<Sid> reached(std::vector<Sid> pending, Next&& next) {
        constexpr std::size_t kMost = 512; // a hierarchy past it is not looked through
        FlatSet<Sid> seen;
        while (!pending.empty() && !unclear_) {
            const auto name = pending.back();
            pending.pop_back();
            if (!seen.insert(name).second) {
                continue;
            }
            asked_.push_back(name);
            ws_.join_those_with(name);
            for (const auto& kin : next(name)) {
                pending.push_back(kin.name);
            }
            unclear_ = seen.size() > kMost;
        }
        return seen;
    }

    /// `Alias = Box; class Sub(Alias)`: of what class it is a name is not told.
    bool another_name(Sid name) {
        bool other = false;
        for (const auto& e : ws_.names.by_name(name)) {
            if (e.family == family_ && extract::names_type(e.kind)) {
                return false;
            }
            other = other || (e.family == family_ && extract::holds_value(e.kind));
        }
        return other;
    }

    Workspace& ws_;
    Sid family_;
    std::vector<Sid>& asked_;
    FlatSet<Sid> below_;
    FlatSet<Sid> above_;
    FlatSet<Sid> shared_;
    bool unclear_ = false;
};

/// One of extract::Held::members, `Box.api`.
struct Member {
    /// By its own name, the last of its path; `?` when it has none to tell, empty for no class.
    std::string_view klass;
    std::string_view name;
};

Member parted(std::string_view member) {
    const auto dot = member.rfind('.');
    const auto path = member.substr(0, dot);
    return {.klass = path.substr(path.find_last_of(".:") + 1), .name = member.substr(dot + 1)};
}

/// Whether `count` files but `except` write `name` on an object of no class they tell. Of a saved
/// workspace no more files are read than it takes: of a common name one or two.
bool written_on_any(Workspace& ws, Sid name, Sid spoken, FileId except, std::size_t count) {
    std::size_t files = 0; // MemberWrites has a write of no class once for each file
    const auto enough = [&](FileId file, Sid on) {
        if (on == MemberWrite::any && file != except && ws.records[file].speech == spoken) {
            ++files;
        }
        return files >= count;
    };
    for (const auto& w : ws.member_writes.writers(name)) {
        if (enough(w.file, w.on)) {
            return true;
        }
    }
    while (const auto file = ws.join_one_with(name)) {
        if (std::ranges::binary_search(ws.records[*file].member_writes,
                                       MemberWrite{.member = name}) &&
            enough(*file, MemberWrite::any)) {
            return true;
        }
    }
    return false;
}

bool written(Workspace& ws, FileId home, const Member& member, std::vector<Sid>& asked) {
    const auto name = ws.strings.intern(member.name);
    asked.push_back(name);
    const auto spoken = ws.records[home].speech;
    const auto family = ws.records[home].family;
    const auto klass = ws.strings.intern(member.klass);
    std::optional<Relations> relations;
    const auto may_be = [&](FileId file, Sid on) {
        if (member.klass.empty() || (file == home && (on == klass || member.klass == "?"))) {
            return false; // of no class, or what the type engine compared
        }
        if (member.klass == "?") {
            return true;
        }
        if (!relations) {
            relations.emplace(ws, family, klass, asked);
        }
        return relations->share(on);
    };
    if (written_on_any(ws, name, spoken, home, 1)) {
        return true;
    }
    for (const auto& w : ws.member_writes.writers(name)) { // all of them, now
        if (w.on != MemberWrite::any && ws.records[w.file].speech == spoken &&
            may_be(w.file, w.on)) {
            return true;
        }
    }
    // A class below gives the member a value of its own (`api = Fake()` in its body, a Ruby
    // `@api` its methods set), or a method. In a base it is what the class gives anew; but a
    // Ruby method there writes the one variable both have.
    const bool ruby = spoken == ws.strings.intern("ruby");
    const bool lua = spoken == ws.strings.intern("lua");
    for (const auto& e : ws.names.by_name(name)) {
        if (e.family != family) {
            continue;
        }
        const auto& there = ws.records[e.ref.file];
        const auto& defs = there.surface().defs;
        const auto parent = defs.parent[e.ref.def];
        if (parent == kNone || !extract::owns_members(defs.kind[parent])) {
            // Lua: `M.api = other` declares a field, `api = other` a global.
            const bool field = there.def_qname[e.ref.def] != name;
            const bool same = member.klass == kLuaGlobals ? !field && !ws.file_local(e) : field;
            if ((ruby || (lua && same)) && e.ref.file != home) {
                return true;
            }
            continue;
        }
        const auto on = there.def_name[parent];
        if (may_be(e.ref.file, on) && (ruby || !relations || !relations->below(on))) {
            return true;
        }
    }
    return false;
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
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (writes_member(facts, r)) {
            out.push_back({.member = strings.intern(facts.str(facts.refs.name[r])),
                           .on = written_on(strings, record, r)});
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

bool written_by_two(Workspace& ws, Sid name, FileId except) {
    return written_on_any(ws, name, ws.records[except].speech, except, 2);
}

bool kin_in_doubt(Workspace& ws, FileId file, Sid klass) {
    std::vector<Sid> asked;
    return Relations(ws, ws.records[file].family, klass, asked).in_doubt();
}

bool written_elsewhere(Workspace& ws, FileId home, std::string_view members,
                       FlatSet<Sid>& consulted) {
    while (!members.empty()) {
        const auto comma = members.find(',');
        const auto one = members.substr(0, comma);
        members = comma == std::string_view::npos ? std::string_view{} : members.substr(comma + 1);
        const auto [it, fresh] = ws.written_answers.try_emplace({home, std::string(one)});
        if (fresh) {
            it->second.written = written(ws, home, parted(one), it->second.asked);
        }
        consulted.insert(it->second.asked.begin(), it->second.asked.end());
        if (it->second.written) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve
