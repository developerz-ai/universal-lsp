// Go: a struct that embeds a type has a field of its name. `ObjectMeta:` in `api.Pod{..}` and
// `pod.ObjectMeta` are written anew with the type, or nothing compiles; the field that another
// struct has under that name is none of its business.
#include "index/base_names.hpp"
#include "index/name_verdict.hpp"
#include "index/type_scopes.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

bool embeds(const QueryEdge& e) {
    return e.kind == EdgeKind::extends || e.kind == EdgeKind::extends_candidate ||
           e.kind == EdgeKind::implements;
}

/// What some structs have, all as deep, under the subject's name.
struct Level {
    bool ours = false;
    bool another = false;
    bool untold = false; // one of them may have it, and nothing says so
    bool unseen = false; // one embeds what is not here: that may have it, one level down
    std::vector<std::uint32_t> below;
};

void look_into(const IndexSnapshot& snap, const NameSubject& subject, std::uint32_t type,
               Level& level) {
    const auto& t = snap.symbols();
    auto& bases = snap.base_names();
    const auto row = snap.graph().ref(type).row;
    const bool fields = row != kNoIndex && t.kind[row] == NodeKind::struct_;
    if (!fields && (row == kNoIndex || t.kind[row] != NodeKind::interface)) { // that has no fields
        level.untold = true;
        return;
    }
    level.another =
        level.another || std::ranges::any_of(subject.namesakes_in(t.name(row)), [&](Row namesake) {
            return type_of_member(snap, namesake) == row;
        });
    bool called_so = false;
    for (const auto base : bases.of(snap, type)) {
        const auto its = snap.graph().ref(base).row;
        if (fields && its != kNoIndex && t.name(its) == subject.name) {
            called_so = true;
            (subject.has_node(base) ? level.ours : level.another) = true;
        }
        level.below.push_back(base);
    }
    if (bases.open_ended(snap, type)) {
        level.unseen = true;
        level.untold =
            level.untold || (fields && !called_so && bases.names(snap, type, subject.name));
    }
}

/// Whose the field or method is that `type` has under the subject's name, by Go's own rule: the one
/// that is the fewest structs down.
Has field_of(const IndexSnapshot& snap, const NameSubject& subject, std::uint32_t type) {
    std::set<std::uint32_t> seen{type};
    bool unseen = false;
    for (std::vector<std::uint32_t> now{type}; !now.empty();) {
        Level level;
        for (const auto each : now) {
            look_into(snap, subject, each, level);
        }
        if (level.untold || (level.ours && level.another)) {
            return Has::either;
        }
        if (level.ours || level.another) {
            return level.ours ? Has::subject : Has::another;
        }
        if (unseen) {
            return Has::either;
        }
        unseen = level.unseen;
        std::erase_if(level.below, [&](std::uint32_t each) { return !seen.insert(each).second; });
        now = std::move(level.below);
    }
    return unseen ? Has::either : Has::another;
}

/// The same of what `packages`, by their directories, call `type`.
Has field_of(const IndexSnapshot& snap, const NameSubject& subject, std::string_view type,
             const std::set<std::string_view>& packages) {
    const auto& t = snap.symbols();
    std::optional<Has> told;
    for (const Row row : snap.exact(type)) {
        if (t.name(row) != type || t.language(row) != "go" || !names_type(t.kind[row]) ||
            !packages.contains(directory_of(snap.files()[snap.row_file(row)]->path))) {
            continue;
        }
        const auto its = field_of(snap, subject, snap.row_node(row));
        if (its == Has::either || (told && *told != its)) {
            return Has::either;
        }
        told = its;
    }
    return told.value_or(Has::either);
}

} // namespace

bool is_embedded(const IndexSnapshot& snap, std::span<const std::uint32_t> types) {
    return std::ranges::any_of(types, [&](std::uint32_t type) {
        return std::ranges::any_of(snap.graph().in(type), embeds);
    });
}

const NameSubject::FieldOwners& NameSubject::field_owners(const IndexSnapshot& snap) const {
    field_owners_asked_.call([&] {
        const auto& t = snap.symbols();
        std::vector<std::uint32_t> queue(nodes.begin(), nodes.end());
        std::set<std::uint32_t> seen(nodes.begin(), nodes.end());
        const auto add = [&](std::uint32_t one) {
            if (seen.insert(one).second) {
                queue.push_back(one);
            }
        };
        for (const Namesake& other : namesakes()) {
            const Row of =
                names_type(t.kind[other.first]) ? other.first : type_of_member(snap, other.first);
            if (of != kNoIndex && t.language(of) == "go") {
                add(snap.row_node(of));
            }
        }
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const auto one = queue[i];
            for (const QueryEdge& e : snap.graph().in(one)) {
                if (!embeds(e)) {
                    continue;
                }
                const NodeRef& from = snap.graph().ref(e.node);
                if (from.row == kNoIndex || !names_type(t.kind[from.row])) {
                    field_owners_.unnamed.insert(from.file); // what a variable or a function writes
                } else {
                    add(e.node);
                }
            }
            const Row row = snap.graph().ref(one).row;
            if (has_node(one) || row == kNoIndex || t.kind[row] != NodeKind::struct_) {
                continue; // who has a value of an interface asks for no field
            }
            const auto whose = field_of(snap, *this, one);
            const auto directory = directory_of(snap.files()[snap.row_file(row)]->path);
            if (whose != Has::another) {
                field_owners_.ours[std::string(t.name(row))].emplace(directory);
            }
            if (whose != Has::subject) {
                field_owners_.others[std::string(t.name(row))].emplace(directory);
            }
        }
    });
    return field_owners_;
}

/// The directories of the packages that `qualifier` is here, `api` of `api.Pod`; "": its own.
std::set<std::string_view> FileNames::packages(std::string_view qualifier, std::uint32_t begin) {
    if (qualifier.empty()) {
        return {directory_of(snap_.files()[file_]->path)};
    }
    std::set<std::string_view> out;
    for (const auto import : binding(qualifier, begin)) {
        out.merge(files_.packages(facts_->str(facts_->imports.spec[import])));
    }
    return out;
}

/// Whether the file names a struct where the field is another's, and none that has it of the
/// subject.
bool FileNames::names_others_alone(const NameSubject& subject) {
    const auto& owners = subject.field_owners(snap_);
    if (owners.unnamed.contains(file_)) {
        return false;
    }
    const auto& refs = facts_->refs;
    std::map<std::string_view, std::set<std::string_view>> known; // packages(), by the qualifier
    const auto has = [&](const auto& structs, std::uint32_t ref) {
        const auto named = structs.find(facts_->str(refs.name[ref]));
        if (named == structs.end()) {
            return false;
        }
        const auto qualifier = facts_->str(refs.receiver[ref]);
        const auto [at, fresh] = known.try_emplace(qualifier);
        if (fresh) {
            at->second = packages(qualifier, refs.range[ref].bytes.begin);
        }
        return std::ranges::any_of(at->second, [&](std::string_view directory) {
            return named->second.contains(std::string(directory));
        });
    };
    bool others = false;
    for (std::uint32_t ref = 0; ref < refs.size(); ++ref) {
        if (has(owners.ours, ref)) {
            return false;
        }
        others = others || has(owners.others, ref);
    }
    return others;
}

/// What the key of a literal or the member at `begin` is to a type that is embedded: `taken` where
/// the struct it is of has that as a field, `explained` where it has another or none. Where nobody
/// says which struct that is, `presumed` in a file that names one with another and none with that.
/// Nothing for any other place. Of a type that none embeds it knows what is called alone.
std::optional<NameVerdict> FileNames::embedded(const NameSubject& subject, const Place& place,
                                               std::uint32_t begin) {
    const bool key = place.kind == Place::Kind::key;
    const bool member = place.kind == Place::Kind::member && !place.receiver.empty();
    if (!subject.type || language_->id() != "go" || (!key && !member)) {
        return std::nullopt;
    }
    const std::string_view receiver = place.receiver;
    const auto of_the_package = [&] { // called what its files say, and no path: `shop/v2`
        const Row row = snap_.graph().ref(subject.nodes.front()).row;
        const auto at = static_cast<std::uint32_t>(receiver.data() - text_.data());
        return receiver == snap_.files()[snap_.row_file(row)]->extracted->surface().package &&
               !names_a_value(receiver, at) && !declares(receiver);
    };
    if (member && first_part(receiver) == receiver &&
        (!binding(receiver, begin).empty() || of_the_package())) {
        return std::nullopt; // `meta.ObjectMeta`, of the package
    }
    // `x.Meta()` is a method, for a struct is not called: a `type Meta func()` may be.
    const auto ref = key ? std::nullopt : reference(subject.name, begin);
    if (ref && facts_->refs.context[*ref] == RefContext::call &&
        snap_.symbols().kind[snap_.graph().ref(subject.nodes.front()).row] != NodeKind::type) {
        return NameVerdict::explained;
    }
    if (!subject.embedded) {
        return std::nullopt;
    }
    std::string_view type = key ? receiver : std::string_view{};
    if (ref) {
        type = proven_type(subject, *ref);
    }
    type.remove_prefix(std::min(type.find_first_not_of("*&"), type.size()));
    if (type.empty() || type.find_first_of(" []{}()") != std::string_view::npos) {
        const auto [named, unasked] = fields_.try_emplace({&subject, std::string{}}, Has::either);
        if (unasked && names_others_alone(subject)) {
            named->second = Has::another;
        }
        return named->second == Has::another ? NameVerdict::presumed : NameVerdict::open;
    }
    if (type == NameSyntax::kOwnField) {
        return NameVerdict::explained;
    }
    const auto [known, fresh] = fields_.try_emplace({&subject, std::string(type)});
    if (fresh) {
        const auto name = last_part(type);
        known->second =
            field_of(snap_, subject, name,
                     packages(name == type ? std::string_view{} : first_part(type), begin));
    }
    return known->second == Has::subject   ? NameVerdict::taken
           : known->second == Has::another ? NameVerdict::explained
                                           : NameVerdict::open;
}

} // namespace ulsp::indexer
