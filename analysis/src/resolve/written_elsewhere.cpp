// Whether another file, or another class, may write a member that no declaration types
// (member_writes.hpp).
#include "analysis/extract/type_hints.hpp"
#include "member_writes.hpp"
#include "outcome.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;

/// `till` of `shop/till.py` and of `shop/till/__init__.py`.
std::string_view module_name(std::string_view path) {
    return paths::stem(paths::stem(path) == "__init__" ? paths::dirname(path) : path);
}

/// The classes that may have an instance in common with one, by name.
class Relations {
public:
    /// `declares` is `klass` or a base of it.
    Relations(Workspace& ws, Sid family, Sid klass, Sid declares, std::vector<Sid>& asked)
        : ws_(ws), family_(family), asked_(asked) {
        below_ = reached({klass}, [&](Sid name) { return ws_.member_writes.heirs(name); });
        above_ = reached({declares}, [&](Sid name) { return ws_.member_writes.bases(name); });
        shared_ = reached(std::vector<Sid>(below_.begin(), below_.end()),
                          [&](Sid name) { return ws_.member_writes.bases(name); });
        for (const auto name : shared_) {
            unclear_ = unclear_ || another_name(name);
        }
        above_.erase(declares);
    }

    /// An instance of the class may be one of `other` too.
    bool share(Sid other) {
        if (unclear_ || shared_.contains(other)) {
            return true;
        }
        const auto up = reached({other}, [&](Sid name) { return ws_.member_writes.bases(name); });
        return unclear_ || std::ranges::any_of(up, [&](Sid name) { return another_name(name); });
    }

    /// The same of what a file calls `thing`: a class, an object that it imports, what a function
    /// gives. One that nobody knows the type of has no say.
    bool shares_thing(Sid thing, int depth = 0) {
        constexpr int kMost = 4; // functions, each of which gives what the next one does
        if (depth > kMost) {
            return true;
        }
        asked_.push_back(thing);
        ws_.join_those_with(thing);
        bool here = false; // else it is the library's, which may be a base of the class
        bool type = false;
        std::vector<SymRef> values;
        for (const auto& e : ws_.names.by_name(thing)) {
            if (e.family != family_ ||
                ws_.records[e.ref.file].surface().defs.parent[e.ref.def] != kNone) {
                continue;
            }
            here = true;
            if (extract::names_type(e.kind) && e.kind != extract::DefKind::type) {
                type = true;
            } else {
                values.push_back(e.ref);
            }
        }
        for (const auto value : in_own_order(ws_, std::move(values))) {
            const auto& there = ws_.records[value.file];
            const auto& facts = there.surface();
            if (shares_type(there, facts.str(facts.defs.type[value.def]), depth)) {
                return true;
            }
        }
        left_open_ = left_open_ || (depth == 0 && here && !type);
        return (type || !here) && (any_fits(thing) || share(thing));
    }

    /// Some of the things that were asked about share nothing as far as they say, and are no class:
    /// `x: T` of an imported `T = TypeVar("T")`, `type Some = Box | Till`.
    bool left_open() const { return left_open_; }

    bool in_doubt() const { return unclear_; }

    /// `other` is a base of the one that declares the member, which gives it anew.
    bool below(Sid other) const { return above_.contains(other); }

private:
    /// `class Has(Protocol)`: an object of any class with such members is one.
    bool any_fits(Sid cls) const {
        const auto protocol = ws_.strings.find("Protocol");
        return protocol && std::ranges::any_of(ws_.member_writes.bases(cls), [&](const auto& kin) {
                   return kin.name == *protocol;
               });
    }

    /// `type` as `there` says it (Defs::type): `Box`, `Box()`, `shop . Box . __new__()~.`.
    bool shares_type(const FileRecord& there, std::string_view type, int depth) {
        type = extract::untagged(extract::held(type).type);
        type = type.substr(0, type.find(" . __new__()~"));
        type.remove_suffix(type.ends_with("()") ? 2 : 0);
        if (type.empty() || type.find_first_of(" ()'<|") != std::string_view::npos) {
            return !type.empty(); // of what another one has or gives
        }
        const auto name = ws_.strings.intern(type.substr(type.rfind('.') + 1)); // npos + 1 is 0
        const auto& imports = there.surface().imports;
        bool renamed = false; // `from kit import Box as Till`
        for (const auto at : there.bound.find(name)) {
            const auto exported = there.surface().str(imports.exported_names[at]);
            if (!exported.empty() && shares_thing(ws_.strings.intern(exported), depth + 1)) {
                return true;
            }
            renamed = true;
        }
        return !renamed && shares_thing(name, depth + 1);
    }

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
    bool left_open_ = false;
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

/// Whether `count` files but `except` write `name` on what may be anything, or `on` that
/// (MemberWrite::on). Of a saved workspace no more files are read than it takes: of a common name
/// one or two.
bool written_on_any(Workspace& ws, Sid name, Sid on, Sid spoken, FileId except, std::size_t count) {
    std::size_t files = 0; // MemberWrites has a write of MemberWrite::any once for each file
    const auto enough = [&](FileId file, Sid whose) {
        if ((whose == MemberWrite::any || whose == on) && file != except &&
            ws.records[file].speech == spoken) {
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
        const auto writes = std::ranges::equal_range(ws.records[*file].member_writes, name, {},
                                                     &MemberWrite::member);
        if (std::ranges::any_of(writes, [&](const auto& w) { return enough(*file, w.on); })) {
            return true;
        }
    }
    return false;
}

/// Python: whether methods alone give `klass` of `record` its `name`, `self.api = Api()`. Of what
/// its body has, `name = CharField()`, a framework may make another thing in each object (Django's
/// models), and any write may be one of those.
bool given_by_methods(Workspace& ws, FileId file, Sid klass, Sid name) {
    const auto& record = ws.records[file];
    const auto& defs = record.surface().defs;
    bool found = false;
    for (const auto row : record.by_name.find(name)) {
        const auto cls = defs.parent[row];
        if (cls == kNone || record.def_name[cls] != klass) {
            continue;
        }
        // The method that starts last before it is the one around it, if any.
        if (!assigned_in(defs, python_class_body(ws, {file, cls}).method_before(row), row)) {
            return false;
        }
        found = true;
    }
    return found;
}

/// Python: `name` is a member of so few classes that each may be compared with every class that
/// reads one, and who asks waits for all their bases. Of a common name no more files are read than
/// it takes to say no.
bool few_have(Workspace& ws, Sid name, Sid spoken) {
    constexpr std::size_t kMost = 64;
    std::size_t classes = 0;
    const auto many = [&](FileId file, Sid on) {
        classes += MemberWrite::of_class(on) && ws.records[file].speech == spoken ? 1U : 0U;
        return classes > kMost;
    };
    if (ws.names.by_name(name).size() > 4 * kMost ||
        std::ranges::any_of(ws.member_writes.writers(name),
                            [&](const auto& w) { return many(w.file, w.on); })) {
        return false;
    }
    while (const auto file = ws.join_one_with(name)) {
        const auto writes = std::ranges::equal_range(ws.records[*file].member_writes, name, {},
                                                     &MemberWrite::member);
        if (std::ranges::any_of(writes, [&](const auto& w) { return many(*file, w.on); })) {
            return false;
        }
    }
    return true;
}

/// `reads`: the class that the member is read of, that of `member` or one below it.
WrittenBy written(Workspace& ws, FileId home, const Member& member, Sid reads,
                  std::vector<Sid>& asked) {
    const auto name = ws.strings.intern(member.name);
    asked.push_back(name);
    const auto spoken = ws.records[home].speech;
    const auto family = ws.records[home].family;
    const auto klass = ws.strings.intern(member.klass);
    const bool python = spoken == ws.strings.intern("python");
    const auto compared = [&](FileId file, Sid on) { // by the type engine; or the class is none
        return member.klass.empty() || (file == home && (on == klass || member.klass == "?"));
    };
    std::optional<Relations> relations;
    // Asks in the order of the names, whoever has them: those before the one that may be the class
    // are waited for too.
    const auto any_may_be = [&](std::vector<Sid> names, const auto& may_be) {
        if (names.empty()) {
            return false;
        }
        std::ranges::sort(names, {}, [&](Sid each) { return ws.strings.str(each); });
        const auto again = std::ranges::unique(names);
        names.erase(again.begin(), again.end());
        if (!relations) {
            relations.emplace(ws, family, reads, klass, asked);
        }
        auto& with = *relations;
        return std::ranges::any_of(names, [&](Sid each) { return may_be(with, each); });
    };
    // In Python what is of no class is a variable of the module. What is written on an object that
    // nobody tells the class of is taken for no write of what a method gives its own, as a type
    // checker takes it: the class says what its objects hold.
    const bool given =
        python && given_by_methods(ws, home, klass, name) && few_have(ws, name, spoken);
    const auto unknown =
        member.klass.empty()
            ? MemberWrite::of_module(ws.strings.intern(module_name(ws.files.path(home))))
        : given ? MemberWrite::some_class
                : MemberWrite::object;
    if (written_on_any(ws, name, unknown, spoken, home, 1) ||
        (member.klass.empty() && // the module writes its own by an import of itself
         std::ranges::binary_search(ws.records[home].member_writes,
                                    MemberWrite{.member = name, .on = unknown}))) {
        return WrittenBy::another;
    }
    std::vector<Sid> written_on;
    for (const auto& w : ws.member_writes.writers(name)) { // all of them, now
        if (MemberWrite::of_class(w.on) && ws.records[w.file].speech == spoken &&
            !compared(w.file, w.on)) {
            written_on.push_back(w.on);
        }
    }
    const bool nameless = member.klass == "?"; // then any other may be the one
    if (nameless ? !written_on.empty()
                 : any_may_be(std::move(written_on), [&](Relations& with, Sid on) {
                       return python ? with.shares_thing(on) : with.share(on);
                   })) {
        return WrittenBy::another;
    }
    const bool open = relations && relations->left_open(); // as MemberWrite::object
    if (open && !given) {
        return WrittenBy::another;
    }
    // A class below gives the member a value of its own (`api = Fake()` in its body, a Ruby
    // `@api` its methods set), or a method. In a base it is what the class gives anew; but a
    // Ruby method there writes the one variable both have.
    const bool ruby = spoken == ws.strings.intern("ruby");
    const bool lua = spoken == ws.strings.intern("lua");
    std::vector<Sid> declared_in;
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
                return WrittenBy::another;
            }
            continue;
        }
        if (!compared(e.ref.file, there.def_name[parent])) {
            declared_in.push_back(there.def_name[parent]);
        }
    }
    if (nameless ? !declared_in.empty()
                 : any_may_be(std::move(declared_in), [&](Relations& with, Sid on) {
                       return (ruby || !with.below(on)) && with.share(on);
                   })) {
        return WrittenBy::another;
    }
    return given && (open || written_on_any(ws, name, MemberWrite::object, spoken, home, 1))
               ? WrittenBy::stranger
               : WrittenBy::nobody;
}

} // namespace

bool written_by_two(Workspace& ws, Sid name, FileId except) {
    return written_on_any(ws, name, MemberWrite::any, ws.records[except].speech, except, 2);
}

bool kin_in_doubt(Workspace& ws, FileId file, Sid klass) {
    std::vector<Sid> asked;
    return Relations(ws, ws.records[file].family, klass, klass, asked).in_doubt();
}

bool written_elsewhere(Workspace& ws, FileId home, std::string_view members,
                       FlatSet<Sid>& consulted, std::optional<ReadOf> of) {
    while (!members.empty()) {
        const auto comma = members.find(',');
        const auto one = members.substr(0, comma);
        members = comma == std::string_view::npos ? std::string_view{} : members.substr(comma + 1);
        const auto member = parted(one);
        const auto declares = ws.strings.intern(member.klass);
        const bool below = of && of->declares == declares && of->reads != declares &&
                           few_have(ws, ws.strings.intern(member.name), ws.records[home].speech);
        const auto reads = below ? of->reads : declares;
        const auto [it, fresh] = ws.written_answers.try_emplace({home, std::string(one), reads});
        if (fresh) {
            it->second.by = written(ws, home, member, reads, it->second.asked);
        }
        consulted.insert(it->second.asked.begin(), it->second.asked.end());
        if (it->second.by == WrittenBy::another) {
            return true;
        }
        ws.on_trust = ws.on_trust || it->second.by == WrittenBy::stranger;
    }
    return false;
}

bool written_by_others(Workspace& ws, FileId home, std::uint32_t offset, std::string_view members,
                       FlatSet<Sid>& consulted) {
    if (members.empty()) {
        return false;
    }
    if (home != ws.asking) { // an offset says nothing of another file's strings
        return written_elsewhere(ws, home, members, consulted);
    }
    auto known = ws.written_here.find(offset);
    if (known == ws.written_here.end()) {
        const bool before = std::exchange(ws.on_trust, false);
        const bool another = written_elsewhere(ws, home, members, consulted);
        const auto by = another       ? WrittenBy::another
                        : ws.on_trust ? WrittenBy::stranger
                                      : WrittenBy::nobody;
        ws.on_trust = before;
        known = ws.written_here.emplace(offset, by).first;
    } // else all that it depends on is among the file's by then
    ws.on_trust = ws.on_trust || known->second == WrittenBy::stranger;
    return known->second == WrittenBy::another;
}

} // namespace ulsp::analysis::resolve
