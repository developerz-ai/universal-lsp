#include "index/gone_definitions.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/def_extents.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/helpers.hpp"
#include "index/gone_uses.hpp"
#include "index/name_subject.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_set>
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

/// The language that the index reads the file in, whatever its name was before.
const analysis::parse::Language* language_of(const IndexSnapshot& snap, const EarlierFile& file) {
    for (const std::string& path : {file.path, file.now}) {
        if (const auto* const facts = indexed(snap, path)) {
            return snap.languages().find(facts->language);
        }
    }
    return snap.languages().detect(file.path, file.text.text);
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

/// The type or the module that `def` is in, by its simple name; "" for none.
std::string_view owner_in(const FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto up = defs.parent[def];
    return up == kNone ? owner_part(facts.str(defs.qualified_name[def]))
                       : last_part(facts.str(defs.name[up]));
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

/// The definitions of `facts` that other code can name and that `left` has no more: by their whole
/// names, or their own where EarlierText::whole is false. What was in a type that is gone goes with
/// it: who has one of those wrote the name of the type. So does a constructor, whose class says who
/// makes one. And a test: a runner starts it, and no code.
void add_gone(const FileFacts& facts, const EarlierFile& file, const FileFacts* left,
              std::string_view package, const analysis::parse::Language& language,
              std::vector<GoneName>& out) {
    const auto& defs = facts.defs;
    const auto named = [&](const FileFacts& of, std::uint32_t def) {
        return of.str(file.text.whole ? of.defs.qualified_name[def] : of.defs.name[def]);
    };
    std::unordered_set<std::string_view> names;
    for (std::uint32_t def = 0; left != nullptr && def < left->defs.size(); ++def) {
        names.insert(named(*left, def));
    }
    std::vector<bool> within(defs.size(), false); // a function, or a type that is gone
    for (std::uint32_t def = 0; def < defs.size(); ++def) {
        const auto kind = defs.kind[def];
        const auto up = defs.parent[def];
        const bool gone = !names.contains(named(facts, def));
        const bool field = kind == DefKind::field;
        const bool in_function = up != kNone && analysis::extract::callable(defs.kind[up]);
        const bool hidden = up != kNone && (within[up] || (in_function && !field));
        within[def] = hidden || (gone && analysis::extract::names_type(kind));
        const auto test = tested(facts, def);
        const bool provider = test && analysis::extract::provides(*test);
        if (hidden || !gone || kind == DefKind::section || kind == DefKind::route ||
            (field && !in_a_type(facts, def)) || (test && !provider) ||
            language.constructs(facts.str(defs.name[def]), owner_in(facts, def))) {
            continue;
        }
        GoneName name;
        name.told = {.path = file.path,
                     .name = std::string(facts.str(defs.qualified_name[def])),
                     .kind = std::string(analysis::extract::to_string(kind)),
                     .line = file.text.whole ? defs.name_range[def].start_line + 1 : 0,
                     .uses = {}};
        name.name = std::string(facts.str(defs.name[def]));
        name.language = facts.language;
        name.package = std::string(package);
        const bool given = !analysis::extract::given_to(facts, def).empty();
        name.owner = given ? std::string() : std::string(owner_in(facts, def));
        name.member = given || analysis::extract::is_member(facts, def);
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

GoneFrom gone_from(const IndexSnapshot& snap, const std::filesystem::path& root,
                   std::span<const EarlierFile> files, const DiffAsk& ask) {
    std::atomic<std::size_t> unread{0};
    std::vector<std::vector<GoneName>> found(files.size());
    core::Helpers helpers(ask.threads);
    helpers.each(files.size(), [&](std::size_t i) {
        const EarlierFile& file = files[i];
        const auto* const language = language_of(snap, file);
        if (language == nullptr || analysis::index::is_document(language->id())) {
            return;
        }
        const auto facts = ask.expired && ask.expired()
                               ? std::nullopt
                               : definitions_of(snap, *language, file.text.text);
        if (!facts) {
            ++unread;
            return;
        }
        const auto* const left = indexed(snap, file.path);
        const auto* const now = file.text.whole ? nullptr : left; // a few lines say no package
        add_gone(*facts, file, left, now == nullptr ? facts->package : now->package, *language,
                 found[i]);
    });
    std::vector<GoneName> names;
    for (auto& each : found) {
        std::ranges::move(each, std::back_inserter(names));
    }
    const bool late = !find_uses(snap, root, names, ask.expired);
    std::erase_if(names, [&](const GoneName& name) {
        return name.told.uses.empty() && stands_elsewhere(snap, name);
    });
    GoneFrom out;
    out.unread = late ? files.size() : unread.load();
    for (GoneName& name : names) {
        out.definitions.push_back(std::move(name.told));
    }
    std::ranges::stable_sort(out.definitions, {}, [](const GoneDefinition& gone) {
        return std::tie(gone.path, gone.line);
    });
    return out;
}

} // namespace ulsp::indexer
