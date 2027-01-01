// Go: a struct that embeds a type has a field of its name. `ObjectMeta:` in `api.Pod{..}` and
// `pod.ObjectMeta` are written anew with the type, or nothing compiles; the field that another
// struct has under that name is none of its business.
#include "index/base_names.hpp"
#include "index/name_verdict.hpp"
#include "index/type_scopes.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

bool is_embedded(const IndexSnapshot& snap, std::span<const std::uint32_t> types) {
    return std::ranges::any_of(types, [&](std::uint32_t type) {
        return std::ranges::any_of(snap.graph().in(type), [](const QueryEdge& e) {
            return e.kind == EdgeKind::extends || e.kind == EdgeKind::extends_candidate ||
                   e.kind == EdgeKind::implements;
        });
    });
}

namespace {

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
    const auto row = snap.graph().ref(type).row;
    const bool fields = row != kNoIndex && t.kind[row] == NodeKind::struct_;
    if (!fields && (row == kNoIndex || t.kind[row] != NodeKind::interface)) { // that has no fields
        level.untold = true; // `type Mine api.Pod` has what that has
        return;
    }
    level.another =
        level.another || std::ranges::any_of(subject.namesakes_in(t.name(row)), [&](Row namesake) {
            return type_of_member(snap, namesake) == row;
        });
    auto& bases = snap.base_names();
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

/// What the key of a literal or the member at `begin` is to a type that is embedded: `taken` where
/// the struct it is of has that as a field, `explained` where it has another or none. Nothing for
/// any other place, and for a type that none embeds.
std::optional<NameVerdict> FileNames::embedded(const NameSubject& subject, const Place& place,
                                               std::uint32_t begin) {
    const bool key = place.kind == Place::Kind::key;
    const bool member = place.kind == Place::Kind::member && !place.receiver.empty();
    if (!subject.embedded || language_->id() != "go" || (!key && !member)) {
        return std::nullopt;
    }
    const std::string_view receiver = place.receiver;
    if (member && first_part(receiver) == receiver && !binding(receiver, begin).empty()) {
        return std::nullopt; // `meta.ObjectMeta`, of the package
    }
    std::string_view type = key ? receiver : std::string_view{};
    if (const auto ref = key ? std::nullopt : reference(subject.name, begin)) {
        type = proven_type(subject, *ref);
    }
    type.remove_prefix(std::min(type.find_first_not_of("*&"), type.size()));
    if (type.empty() || type.find_first_of(" []{}()") != std::string_view::npos) {
        return NameVerdict::open;
    }
    if (type == NameSyntax::kOwnField) {
        return NameVerdict::explained;
    }
    const auto [known, fresh] = fields_.try_emplace({&subject, std::string(type)});
    if (fresh) {
        const auto name = last_part(type);
        std::set<std::string_view> packages; // its own, or what it imports as `api` of `api.Pod`
        if (name == type) {
            packages.insert(directory_of(snap_.files()[file_]->path));
        } else {
            for (const auto import : binding(first_part(type), begin)) {
                packages.merge(files_.packages(facts_->str(facts_->imports.spec[import])));
            }
        }
        known->second = field_of(snap_, subject, name, packages);
    }
    return known->second == Has::subject   ? NameVerdict::taken
           : known->second == Has::another ? NameVerdict::explained
                                           : NameVerdict::open;
}

} // namespace ulsp::indexer
