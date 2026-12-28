#include "shared_packages.hpp"

#include "analysis/resolve/accessors.hpp"
#include "analysis/resolve/jvm_source_roots.hpp"
#include "package_paths.hpp"
#include "paths.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;
using extract::Visibility;
using graph::EdgeKind;
using graph::Provenance;

bool has_packages(const FileRecord& record) {
    return record.unseen_names == extract::UnseenNames::package;
}

/// A definition that a file's class holds: outside every type, and not one.
bool of_the_file(const extract::FileFacts& facts, std::uint32_t def) {
    const auto kind = facts.defs.kind[def];
    return facts.defs.parent[def] == kNone &&
           (extract::callable(kind) || extract::holds_value(kind));
}

bool shown(const extract::FileFacts& facts, std::uint32_t def) {
    const auto visibility = facts.defs.visibility[def];
    return visibility != Visibility::private_ && visibility != Visibility::file;
}

bool property(DefKind kind) {
    return extract::holds_value(kind) && kind != DefKind::enum_member;
}

/// What a method's parameters say of its being an accessor: a getter takes none, a setter one.
/// One whose parameters are not told may be.
bool takes_as_accessor(const extract::FileFacts& facts, std::uint32_t def, bool writes) {
    const auto said = facts.parameters_of(def);
    if (said.empty()) {
        return true;
    }
    int depth = 0;
    const bool several = std::ranges::any_of(said, [&](char c) {
        depth += c == '(' || c == '<' ? 1 : c == ')' || c == '>' ? -1 : 0;
        return c == ',' && depth == 1;
    });
    return writes ? said != "()" && !several : said == "()";
}

} // namespace

bool shares_packages(const FileRecord& a, const FileRecord& b) noexcept {
    return a.family == b.family && has_packages(a) && has_packages(b) && a.language != b.language;
}

bool seen_bare(const FileRecord& reader, const FileRecord& there, std::uint32_t def) {
    if (def == kNone || !shares_packages(reader, there)) {
        return true;
    }
    const auto kind = there.surface().defs.kind[def];
    return extract::names_type(kind) && kind != DefKind::type;
}

std::string file_class(const FileRecord& record, std::string_view path) {
    const auto& facts = record.surface();
    const auto& ending = record.elsewhere->file_class;
    if (!ending) {
        return {};
    }
    std::uint32_t def = 0;
    while (def < facts.defs.size() && !of_the_file(facts, def)) {
        ++def;
    }
    if (def == facts.defs.size()) {
        return {};
    }
    const auto& given = *facts.namespace_aliases;
    for (std::size_t i = 0; i < given.size(); ++i) {
        if (given.target[i].length == 0) {
            return std::string(facts.str(given.name[i]));
        }
    }
    return file_class(path, *ending);
}

std::string file_class(std::string_view path, std::string_view ending) {
    std::string out(paths::without_extension(paths::basename(path)));
    for (auto& c : out) {
        const auto byte = static_cast<unsigned char>(c);
        c = byte >= 0x80 || std::isalnum(byte) != 0 || c == '$' ? c : '_';
    }
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front())) != 0) {
        out.insert(0, 1, '_');
    }
    out.front() = static_cast<unsigned char>(out.front()) < 0x80
                      ? static_cast<char>(std::toupper(static_cast<unsigned char>(out.front())))
                      : out.front();
    out += ending;
    return out;
}

bool names_file_class(const Workspace& ws, const FileRecord& record, std::string_view spec) {
    if (!record.file_class) {
        return false;
    }
    const std::string_view package = record.surface().package;
    if (!package.empty()) {
        if (!spec.starts_with(package) || !spec.substr(package.size()).starts_with('.')) {
            return false;
        }
        spec.remove_prefix(package.size() + 1);
    }
    return spec == ws.strings.str(*record.file_class);
}

EdgeKind through_accessor(const FileRecord& from, const FileRecord& there, std::uint32_t def,
                          std::string_view name, EdgeKind edge) {
    if (def == kNone || !shares_packages(from, there)) {
        return edge;
    }
    const auto& facts = there.surface();
    if (edge == EdgeKind::calls && property(facts.defs.kind[def])) {
        return names_setter(name) ? EdgeKind::writes : EdgeKind::reads;
    }
    if ((edge != EdgeKind::reads && edge != EdgeKind::writes) ||
        !extract::callable(facts.defs.kind[def])) {
        return edge;
    }
    // `door.isOpen` is spelled as the method is; `door::getName` names it, and runs nothing.
    const auto properties = properties_of(name);
    const bool runs = facts.str(facts.defs.name[def]) != name ||
                      std::ranges::find(properties, name) != properties.end();
    return runs ? EdgeKind::calls : edge;
}

const FileRecord& SharedPackages::reader() const {
    return in_.rec(in_.ws_.speaker);
}

bool SharedPackages::reads_properties(const FileRecord& there) const {
    return reader().elsewhere->accessors && !there.elsewhere->accessors;
}

bool SharedPackages::gives_properties(const FileRecord& there) const {
    return there.elsewhere->accessors && !reader().elsewhere->accessors;
}

template <class Take>
std::vector<SymRef> SharedPackages::behind_accessor(FileId file, std::string_view name,
                                                    RefContext context, const Take& take) {
    const auto& there = in_.rec(file);
    const auto& facts = there.surface();
    std::vector<SymRef> out;
    const auto each = [&](const std::vector<std::string>& names, const auto& wanted) {
        for (const auto& other : names) {
            for (const auto row : there.by_name.find(in_.consult(other))) {
                ++in_.ws_.candidates_examined;
                if (wanted(row) && shown(facts, row) && take(row)) {
                    out.push_back({file, row});
                }
            }
        }
    };
    const bool writes = context == RefContext::write;
    if (gives_properties(there) && (context == RefContext::call || context == RefContext::read)) {
        each(properties_of(name),
             [&](std::uint32_t row) { return property(facts.defs.kind[row]); });
    } else if (reads_properties(there) && (writes || context == RefContext::read)) {
        const auto method = [&](bool sets) {
            return [&, sets](std::uint32_t row) {
                return extract::callable(facts.defs.kind[row]) && !there.is_static(row) &&
                       takes_as_accessor(facts, row, sets);
            };
        };
        each(writes ? setters_of(name) : getters_of(name), method(writes));
        if (writes && out.size() > 1) { // the one that takes what the getter gives
            auto setters = std::exchange(out, {});
            each(getters_of(name), method(false));
            const auto type =
                out.size() == 1 ? facts.str(facts.defs.type[out.front().def]) : std::string_view{};
            out = std::move(setters);
            const auto takes = [&](SymRef setter) {
                const auto said = facts.parameters_of(setter.def);
                return said.size() == type.size() + 2 && said.substr(1, type.size()) == type;
            };
            if (!type.empty() && std::ranges::count_if(out, takes) == 1) {
                std::erase_if(out, [&](SymRef setter) { return !takes(setter); });
            }
        }
    }
    return out;
}

std::vector<SymRef> SharedPackages::members(SymRef owner, std::string_view name, RefContext context,
                                            std::vector<SymRef> found) {
    const auto& there = in_.rec(owner.file);
    const auto& facts = there.surface();
    std::erase_if(found, [&](SymRef member) { return !shown(facts, member.def); });
    const auto behind = [&] {
        return behind_accessor(owner.file, name, context, [&](std::uint32_t row) {
            return facts.defs.parent[row] == owner.def;
        });
    };
    if (!reads_properties(there) || (context != RefContext::read && context != RefContext::write)) {
        return found.empty() ? behind() : found;
    }
    // `item.name` is a field in sight, else what `getName()` gives. A method called `name` it
    // is only in `item::name`, where nothing of these is.
    std::vector<SymRef> fields;
    bool in_sight = true;
    for (const auto member : found) {
        if (extract::callable(facts.defs.kind[member.def])) {
            continue;
        }
        if (reader().package == there.package || !package_only(there, member.def)) {
            fields.push_back(member);
            in_sight = in_sight && (reader().package == there.package ||
                                    facts.defs.visibility[member.def] != Visibility::protected_);
        }
    }
    if (!fields.empty() && in_sight) {
        return fields;
    }
    if (auto methods = behind(); !methods.empty()) {
        // A protected field is seen in a class built on this one, and nowhere else.
        fields.insert(fields.end(), methods.begin(), methods.end());
        return fields;
    }
    return fields.empty() ? found : fields;
}

std::vector<SymRef> SharedPackages::of_file_classes(std::span<const FileId> files,
                                                    std::string_view type, std::string_view name,
                                                    RefContext context) {
    std::vector<SymRef> out;
    for (const auto file : files) {
        const auto& there = in_.rec(file);
        if (!shares_packages(in_.self_, there) || !names_file_class(in_.ws_, there, type)) {
            continue;
        }
        const auto& facts = there.surface();
        const auto held = [&](std::uint32_t row) { return of_the_file(facts, row); };
        const auto first = out.size();
        for (const auto row : there.by_name.find(in_.consult(name))) {
            ++in_.ws_.candidates_examined;
            if (held(row) && shown(facts, row) && accepts(context, facts.defs.kind[row])) {
                out.push_back({file, row});
            }
        }
        if (out.size() == first) {
            const auto behind = behind_accessor(file, name, context, held);
            out.insert(out.end(), behind.begin(), behind.end());
        }
    }
    return out;
}

Outcome SharedPackages::of_file_class(std::string_view type, std::string_view name,
                                      RefContext context) {
    auto& ws = in_.ws_;
    const auto& self = in_.self_;
    if (!has_packages(self) || !ws.names.mixed(self.family)) {
        return {};
    }
    const auto cls = in_.consult(type.substr(type.rfind('.') + 1)); // npos + 1 is 0
    std::vector<FileId> files;
    std::ranges::copy_if(ws.file_class(cls), std::back_inserter(files), [&](FileId file) {
        ++ws.candidates_examined;
        return shares_packages(self, in_.rec(file));
    });
    if (files.empty()) {
        return {};
    }
    std::string whole(type);
    if (type.find('.') == std::string_view::npos) {
        // As a type is found: by an import, in the package, by an import on demand.
        std::string_view package = self.surface().package;
        const auto row = self.imports_by_name.find(cls);
        const auto of = [&](std::string_view space) {
            return std::string(space) + (space.empty() ? "" : ".") + std::string(type);
        };
        const auto named = [&](const std::string& spec) {
            return std::ranges::any_of(
                files, [&](FileId file) { return names_file_class(ws, in_.rec(file), spec); });
        };
        whole = row.empty()
                    ? of(package)
                    : std::string(self.surface().str(self.surface().imports.spec[row.front()]));
        for (std::size_t i = 0; row.empty() && i < self.wildcard_imports.size() && !named(whole);
             ++i) {
            const auto star =
                self.surface().str(self.surface().imports.spec[self.wildcard_imports[i]]);
            whole = of(star.substr(0, star.rfind('.')));
        }
        if (in_.by_name(type, RefContext::type, kNone).found()) {
            return {}; // a class of its own is called so
        }
    }
    std::erase_if(files, [&](FileId file) { return !names_file_class(ws, in_.rec(file), whole); });
    ws.jvm_roots(ws.files.path(in_.file_), self.language)
        ->restrict(files, [&](FileId file) { return ws.files.path(file); }, true);
    if (files.empty()) {
        return {};
    }
    auto o = Outcome::of(of_file_classes(files, whole, name, context), Provenance::resolved);
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

bool SharedPackages::holds_object(SymRef owner, std::string_view name) const {
    const auto& there = in_.rec(owner.file);
    if (!shares_packages(reader(), there) ||
        std::ranges::find(there.elsewhere->instances, name) == there.elsewhere->instances.end()) {
        return false;
    }
    // `@JvmField val INSTANCE = Registry()` holds what it says. An enum's constant is one of it.
    const auto& defs = there.surface().defs;
    return std::ranges::none_of(there.by_name.find(in_.consult(name)), [&](std::uint32_t row) {
        ++in_.ws_.candidates_examined;
        return defs.parent[row] == owner.def && defs.kind[row] != DefKind::enum_member;
    });
}

Outcome SharedPackages::member(std::string_view receiver, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    if (!has_packages(in_.self_) || !in_.ws_.names.mixed(in_.self_.family)) {
        return {};
    }
    if (auto o = of_file_class(receiver, name, context); o.kind != Outcome::Kind::none) {
        return o;
    }
    const auto dot = receiver.rfind('.');
    if (dot == std::string_view::npos || dot + 1 == receiver.size() ||
        std::islower(static_cast<unsigned char>(receiver[dot + 1])) != 0) {
        return {}; // most chains: `order.items`
    }
    const auto type = receiver.substr(0, dot);
    const auto owner = [&]() -> std::optional<SymRef> {
        if (const auto cut = type.rfind('.'); cut != std::string_view::npos) {
            return PackagePaths(in_).base(type.substr(0, cut), type.substr(cut + 1), enclosing);
        }
        const auto o = in_.types_named(type, enclosing);
        return o.certain() ? std::optional(o.targets.front()) : std::nullopt;
    }();
    if (!owner || !holds_object(*owner, receiver.substr(dot + 1))) {
        return {};
    }
    auto o = Outcome::of(in_.member_of(*owner, name, context, 0), Provenance::resolved);
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

bool SharedPackages::may_reach(const NameEntry& e) const {
    const auto& there = in_.rec(e.ref.file);
    if (!shares_packages(reader(), there)) {
        return true;
    }
    const auto& facts = there.surface();
    return extract::is_member(facts, e.ref.def) && shown(facts, e.ref.def);
}

void SharedPackages::guess(std::string_view name, RefContext context, std::vector<SymRef>& found) {
    auto& ws = in_.ws_;
    if (!has_packages(reader()) || !ws.names.mixed(reader().family)) {
        return;
    }
    const bool writes = context == RefContext::write;
    const bool properties = context == RefContext::call || context == RefContext::read;
    if (!writes && !properties) {
        return;
    }
    const auto look = [&](const std::vector<std::string>& names, const auto& wanted) {
        for (const auto& other : names) {
            const auto entries = ws.names.by_name(in_.consult(other));
            const bool too_many = entries.size() > std::size_t{4} * kCandidateCap;
            for (const auto& e : entries) {
                ++ws.candidates_examined;
                const auto& there = in_.rec(e.ref.file);
                if (too_many) {
                    found.push_back(e.ref); // over the cap, whichever they are
                    if (found.size() > kCandidateCap) {
                        return;
                    }
                } else if (e.global && shares_packages(reader(), there) && may_reach(e) &&
                           wanted(there, e.ref.def)) {
                    found.push_back(e.ref);
                }
            }
        }
    };
    if (reader().elsewhere->accessors) {
        if (context != RefContext::call) {
            look(writes ? setters_of(name) : getters_of(name),
                 [&](const FileRecord& there, std::uint32_t def) {
                     return reads_properties(there) && !there.is_static(def) &&
                            extract::callable(there.surface().defs.kind[def]) &&
                            takes_as_accessor(there.surface(), def, writes);
                 });
        }
    } else if (properties) {
        look(properties_of(name), [&](const FileRecord& there, std::uint32_t def) {
            return gives_properties(there) && property(there.surface().defs.kind[def]);
        });
    }
}

} // namespace ulsp::analysis::resolve
