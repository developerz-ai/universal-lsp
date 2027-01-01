#include "index/gone_definitions.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/def_extents.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/helpers.hpp"
#include "index/gone_left.hpp"
#include "index/gone_uses.hpp"
#include "index/name_subject.hpp"
#include "index/type_scopes.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::Visibility;

/// The facts of the file at `path` as the index has them; null for one that it has not.
const FileFacts* indexed(const IndexSnapshot& snap, std::string_view path) {
    const auto file = snap.file_index(path);
    return file && !snap.files()[*file]->is_config() ? &snap.files()[*file]->extracted->surface()
                                                     : nullptr;
}

/// The language that the index reads the file in: by the name it has since, unless it came to
/// another language with that. `till.h` alone would say C of what is C++ here.
const analysis::parse::Language* language_of(const IndexSnapshot& snap, const EarlierFile& file) {
    if (const auto* const facts = indexed(snap, file.path)) {
        return snap.languages().find(facts->language);
    }
    const auto* const before = snap.languages().detect(file.path, file.text.text);
    const auto* const facts = indexed(snap, file.now);
    return facts == nullptr ||
                   (before != nullptr && speech(before->id()) != speech(facts->language))
               ? before
               : snap.languages().find(facts->language);
}

/// The definitions of an earlier text. nullopt: it took too long to read.
std::optional<FileFacts> definitions_of(const IndexSnapshot& snap,
                                        const analysis::parse::Language& language,
                                        std::string_view text) {
    const analysis::parse::TimeLimit limit(analysis::parse::kMaxFileTime);
    analysis::extract::DefExtents extents; // definitions are all that is wanted
    analysis::extract::ExtractContext context;
    context.registry = &snap.languages();
    context.extents = &extents;
    auto facts = analysis::extract::extract_file_facts(language, text, context);
    return facts ? std::optional(std::move(facts).value()) : std::nullopt;
}

/// Whether a type is around `def`. A field without one is a key of a data file.
bool in_a_type(const FileFacts& facts, std::uint32_t def) {
    auto up = facts.defs.parent[def];
    while (up != kNone && !analysis::extract::names_type(facts.defs.kind[up])) {
        up = facts.defs.parent[up];
    }
    return up != kNone;
}

/// What a test framework makes of `def`, if anything.
std::optional<analysis::extract::TestKind> tested(const FileFacts& facts, std::uint32_t def) {
    const auto at = std::ranges::find(facts.tests.def, def);
    return at == facts.tests.def.end()
               ? std::nullopt
               : std::optional(
                     facts.tests.kind[static_cast<std::size_t>(at - facts.tests.def.begin())]);
}

/// Whether what is in `now` is named by its package, and in the one that `before` was in: a file
/// that a diff moves takes nothing away from who names that.
bool named_as_before(const FileFacts& before, const FileFacts& now, const EarlierFile& file,
                     const analysis::parse::Language& language) {
    const bool by_directory = language.rules().receivers.directory_package;
    return (by_directory || says_whole_names(now.language)) && before.package == now.package &&
           (!by_directory || directory_of(file.path) == directory_of(file.now));
}

/// How what is in a definition is told of.
enum class Inner : std::uint8_t {
    by_itself,
    unless_moved, // of a type that moved: what moved with it is where the type is
    never,        // of a function, which alone sees it, or of a type that is gone
};

/// The definitions of `facts` that other code can name and that `left` says are gone. What was in a
/// type that is gone goes with it: who has one of those wrote the name of the type. So does a
/// constructor, whose class says who makes one. And a test: a runner starts it, and no code.
void add_gone(const FileFacts& facts, const EarlierFile& file, LeftOfFile& left,
              std::string_view package, const analysis::parse::Language& language,
              std::vector<GoneName>& out) {
    const auto& defs = facts.defs;
    std::vector<Inner> inner(defs.size(), Inner::by_itself);
    for (std::uint32_t def = 0; def < defs.size(); ++def) {
        const auto kind = defs.kind[def];
        const auto up = defs.parent[def];
        const auto fate = left.of(def);
        const bool placed = left.placed(def); // else `up` is of another hunk, and nothing to it
        const bool field = kind == DefKind::field;
        const auto around = up == kNone || !placed ? Inner::by_itself
                            : analysis::extract::callable(defs.kind[up]) && !field ? Inner::never
                                                                                   : inner[up];
        const bool hidden =
            around == Inner::never || (around == Inner::unless_moved && fate == Fate::moved);
        inner[def] = hidden                                 ? around
                     : !analysis::extract::names_type(kind) ? Inner::by_itself
                     : fate == Fate::gone                   ? Inner::never
                     : fate == Fate::moved                  ? Inner::unless_moved
                                                            : Inner::by_itself;
        const auto test = tested(facts, def);
        const bool provider = test && analysis::extract::provides(*test);
        if (hidden || fate == Fate::stays || kind == DefKind::section || kind == DefKind::route ||
            (field && !in_a_type(facts, def)) || (test && !provider) ||
            language.constructs(facts.str(defs.name[def]), owner_in(facts, def))) {
            continue;
        }
        GoneName name;
        name.told = {.path = file.path,
                     .name =
                         std::string(facts.str(placed ? defs.qualified_name[def] : defs.name[def])),
                     .kind = std::string(analysis::extract::to_string(kind)),
                     .line = file.text.whole ? defs.name_range[def].start_line + 1 : 0,
                     .now = fate == Fate::moved ? file.now : std::string(),
                     .certain = fate != Fate::unclear,
                     .uses = {}};
        if (fate != Fate::moved && file.now != file.path) {
            name.since = file.now;
        }
        name.name = std::string(facts.str(defs.name[def]));
        name.language = facts.language;
        name.package = std::string(package);
        const bool given = !analysis::extract::given_to(facts, def).empty();
        name.owner = given || !placed ? std::string() : std::string(owner_in(facts, def));
        name.member = given || analysis::extract::is_member(facts, def);
        name.anywhere = !placed && !given;
        name.file_only = defs.visibility[def] == Visibility::file ||
                         (defs.visibility[def] == Visibility::private_ && up == kNone &&
                          enforces_private(facts.language));
        name.provider = provider;
        out.push_back(std::move(name));
    }
}

/// Whether the index has a definition of that whole name in another file.
bool stands_elsewhere(const IndexSnapshot& snap, const GoneName& name) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(snap.exact(name.name), [&](Row row) {
        return t.qualified_name(row) == name.told.name && t.path(row) != name.told.path &&
               speech(t.language(row)) == speech(name.language);
    });
}

} // namespace

Gone gone_from(const IndexSnapshot& snap, const std::filesystem::path& root,
               std::span<const EarlierFile> files, const DiffAsk& ask) {
    std::atomic<std::size_t> unread{0};
    std::atomic<bool> cut{false};
    std::vector<std::vector<GoneName>> found(files.size());
    core::Helpers helpers(ask.threads);
    helpers.each(files.size(), [&](std::size_t i) {
        const EarlierFile& file = files[i];
        const auto* const language = language_of(snap, file);
        if (language == nullptr || analysis::index::is_document(language->id())) {
            return;
        }
        const bool late = ask.expired && ask.expired();
        if (late) {
            cut = true;
        }
        const auto facts = late ? std::nullopt : definitions_of(snap, *language, file.text.text);
        if (!facts) {
            ++unread;
            return;
        }
        const auto* const left = indexed(snap, file.path);
        const auto* const now = file.now == file.path ? nullptr : indexed(snap, file.now);
        const auto* const held = left != nullptr ? left : now;
        const bool as_before =
            left == nullptr && now != nullptr && named_as_before(*facts, *now, file, *language);
        LeftOfFile those(*facts, file.text, as_before ? now : left, now,
                         [&] { return definitions_of(snap, *language, file.text.after); });
        // A few lines say no package.
        const auto& package = file.text.whole || held == nullptr ? facts->package : held->package;
        add_gone(*facts, file, those, package, *language, found[i]);
    });
    std::vector<GoneName> names;
    for (auto& each : found) {
        std::ranges::move(each, std::back_inserter(names));
    }
    Gone out;
    out.cut = !find_uses(snap, root, names, ask.expired) || cut;
    out.unread = unread.load();
    std::erase_if(names, [&](const GoneName& name) {
        // What only its own file sees is not what another file has under that name.
        return name.told.uses.empty() && !name.file_only && stands_elsewhere(snap, name);
    });
    for (GoneName& name : names) {
        out.definitions.push_back(std::move(name.told));
    }
    std::ranges::stable_sort(out.definitions, {}, [](const GoneDefinition& gone) {
        return std::tie(gone.path, gone.line);
    });
    return out;
}

} // namespace ulsp::indexer
