#include "index/gone_uses.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/index_layout.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/named_files.hpp"
#include "index/parse_budget.hpp"
#include "index/place_verdict.hpp"
#include "index/single_refs.hpp"
#include "index/type_scopes.hpp"
#include "index/workspace_words.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::extract::UnseenNames;
using analysis::index::Row;

/// Whether the package of an import that brings `name`, or what is around it, is `spec`:
/// `shop`, `shop.Till` and `shop.Till.open` of the `open` of `shop.Till`.
bool says_whole(std::string_view spec, const GoneName& name) {
    auto said = spec_components(spec);
    if (!said.empty() && (said.back() == "*" || said.back() == "_")) {
        said.pop_back();
    }
    if (said.empty()) {
        return false;
    }
    if (name.package.empty()) {
        return said.back() == name.name || said.back() == name.owner;
    }
    auto whole = spec_components(name.package);
    const auto told = spec_components(name.told.name); // with the package in some languages
    if (told.size() > whole.size() &&
        std::ranges::equal(whole, std::span(told).first(whole.size()))) {
        whole.clear();
    }
    std::ranges::copy(told, std::back_inserter(whole));
    return said.size() <= whole.size() &&
           std::ranges::equal(said, std::span(whole).first(said.size()));
}

/// What the imports of any file bring, over all the files asked about.
class Brought {
public:
    Brought(const IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// Whether nothing of this workspace is called `spec` in a file of `language`.
    bool outside(std::string_view language, std::string_view spec) {
        const auto group = speech(language);
        auto& at = words_[group];
        if (!at) {
            at = std::make_unique<WorkspaceWords>(snap_, root_, group);
        }
        return at->outside(spec, language);
    }

    /// Whether statement `import` of `file` may bring `name`, or the module that had it.
    bool by(std::uint32_t file, std::uint32_t import, const GoneName& name) {
        const auto& record = *snap_.files()[file];
        const auto language = record.language();
        const auto& facts = record.extracted->facts();
        const auto spec = facts.str(facts.imports.spec[import]);
        if (says_whole_names(language)) {
            return says_whole(spec, name);
        }
        if (names_file(language, spec, name)) {
            return true;
        }
        if (outside(language, spec)) {
            return false;
        }
        const auto files = named(file).of(spec, members(facts, import));
        return files.empty() ||
               std::ranges::any_of(files, [&](std::uint32_t to) { return hands_on(to, name); });
    }

private:
    /// Whether `spec` ends in what an import calls the file that had it, or its directory where
    /// that is the package.
    bool names_file(std::string_view language, std::string_view spec, const GoneName& name) const {
        const auto* rules = snap_.languages().find(language);
        const bool packages = rules != nullptr && rules->rules().receivers.directory_package;
        return std::ranges::any_of(
            std::array<std::string_view, 2>{name.told.path, name.since}, [&](auto path) {
                const auto directory = directory_of(path);
                return !path.empty() &&
                       (spec_names(spec, path) ||
                        (packages && !directory.empty() &&
                         spec_names(spec, std::string(directory.substr(0, directory.size() - 1)) +
                                              ".x")));
            });
    }

    static std::vector<std::string_view> members(const FileFacts& facts, std::uint32_t import) {
        const auto& imports = facts.imports;
        std::vector<std::string_view> out;
        for (std::uint32_t k = 0; k < imports.bound_count[import]; ++k) {
            const auto at = imports.first_bound[import] + k;
            const auto exported = at < imports.exported_names.size()
                                      ? facts.str(imports.exported_names[at])
                                      : std::string_view{};
            if (!exported.empty() || facts.language != "python") {
                out.push_back(exported.empty() ? facts.str(imports.bound_names[at]) : exported);
            }
        }
        return out;
    }

    /// Whether `file` may give out what the file of `name` had: it is that one, or imports it, or
    /// what imports it. Not where it has one of its own.
    bool hands_on(std::uint32_t file, const GoneName& name) {
        constexpr std::size_t most = 64; // files on the way
        std::deque<std::uint32_t> queue{file};
        std::set<std::uint32_t> seen{file};
        for (std::size_t looked = 0; looked < most && !queue.empty(); ++looked) {
            const auto at = queue.front();
            queue.pop_front();
            const auto& record = *snap_.files()[at];
            if (name.was_in(record.path)) {
                return true;
            }
            if (record.is_config() || defines(at, name.name)) {
                continue;
            }
            const auto& imports = record.extracted->surface();
            if (std::ranges::any_of(imports.imports.spec, [&](const auto& spec) {
                    return names_file(record.language(), imports.str(spec), name);
                })) {
                return true;
            }
            for (const auto next : named(at).all()) {
                if (seen.insert(next).second) {
                    queue.push_back(next);
                }
            }
        }
        return false;
    }

    /// Whether `file` declares one called `name` that an import can take.
    bool defines(std::uint32_t file, std::string_view name) const {
        const auto& t = snap_.symbols();
        return std::ranges::any_of(snap_.exact(name), [&](Row row) {
            return snap_.row_file(row) == file && t.name(row) == name && t.parent[row] == kNoIndex;
        });
    }

    NamedFiles& named(std::uint32_t file) {
        return named_.try_emplace(file, snap_, file, root_).first->second;
    }

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::map<std::uint32_t, NamedFiles> named_;
    std::map<std::string_view, std::unique_ptr<WorkspaceWords>> words_; // by speech
};

/// One file, as it was indexed.
class Writer {
public:
    Writer(const IndexSnapshot& snap, const std::filesystem::path& root, std::uint32_t file,
           Brought& brought, ParseBudget& budget)
        : snap_(snap), root_(root), file_(file), record_(*snap.files()[file]),
          facts_(record_.extracted->facts()), language_(snap.languages().find(record_.language())),
          brought_(brought), budget_(budget) {}

    /// Whether reference `ref`, which writes the name, may be of what is gone.
    bool may_mean(const GoneName& name, std::uint32_t ref) {
        const auto& refs = facts_.refs;
        if (language_ == nullptr || (name.file_only && !name.was_in(record_.path)) ||
            refs.keyword_owner(ref) != nullptr) {
            return false;
        }
        const bool import = refs.context[ref] == RefContext::import;
        if (!import && proven(name.name, ref)) {
            return false;
        }
        return refs.receiver[ref].length != 0 && !import ? behind(name, ref)
                                                         : bare(name, ref, import);
    }

private:
    /// Whether it is proven to mean something, which is here then.
    bool proven(const std::string& name, std::uint32_t ref) {
        auto& of = proven_.try_emplace(name, snap_, file_, name).first->second;
        return !of.of(ref, facts_.refs.enclosing[ref]).empty();
    }

    /// The statements that bind `name`, or take what is called so.
    std::vector<std::uint32_t> binding(std::string_view name) const {
        const auto& imports = facts_.imports;
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto first = imports.first_bound[i];
            bool binds = imports.bound_count[i] == 0 && record_.language() == "go" &&
                         spec_names(facts_.str(imports.spec[i]), std::string(name) + ".go");
            for (auto k = first; k < first + imports.bound_count[i]; ++k) {
                const auto bound = facts_.str(imports.bound_names[k]);
                binds = binds || bound == name || first_part(bound) == name ||
                        (k < imports.exported_names.size() &&
                         facts_.str(imports.exported_names[k]) == name);
            }
            if (binds) {
                out.push_back(i);
            }
        }
        return out;
    }

    bool brings(const std::vector<std::uint32_t>& imports, const GoneName& name) {
        return std::ranges::any_of(
            imports, [&](std::uint32_t import) { return brought_.by(file_, import, name); });
    }

    /// `delta` with nothing before it.
    bool bare(const GoneName& name, std::uint32_t ref, bool import) {
        if (const auto rows = binding(name.name); !rows.empty()) {
            return brings(rows, name);
        }
        if (import) { // `import shop.Till`, whose statement binds what the language says it does
            const auto at = facts_.refs.range[ref].bytes.begin;
            const auto& ranges = facts_.imports.range;
            for (std::uint32_t i = 0; i < ranges.size(); ++i) {
                if (ranges[i].bytes.begin <= at && at < ranges[i].bytes.end &&
                    brought_.by(file_, i, name)) {
                    return true;
                }
            }
            return false;
        }
        const auto& rules = language_->rules().receivers;
        if ((name.member ? !moved(name) : name.anywhere) && rules.implicit_self &&
            in_its_type(name, ref)) {
            return true;
        }
        return !name.member && (name.was_in(record_.path) || seen_unsaid(name)) &&
               !local(name.name, ref);
    }

    /// Whether code here may write the bare name of another file's definition that no statement
    /// binds. Of one that moved: whether it could not do that any more.
    bool seen_unsaid(const GoneName& name) {
        const auto& rules = language_->rules().receivers;
        const bool script = is_script(record_.language());
        const bool beside =
            rules.directory_package && directory_of(record_.path) == directory_of(name.told.path);
        switch (script ? UnseenNames::es_module : rules.unseen_names) {
        case UnseenNames::module:
            return beside || all_of_it(name) || (!moved(name) && record_.language() == "rust");
        case UnseenNames::es_module:
            return false;
        case UnseenNames::package:
            return beside || all_of_it(name) ||
                   (!name.package.empty() && facts_.package == name.package);
        default:
            return !moved(name);
        }
    }

    /// Whether it is there all the same, for who does not go by the file, or the package, it is in.
    static bool moved(const GoneName& name) { return !name.told.now.empty(); }

    /// Whether a statement takes all that the file, or the package, of `name` had.
    bool all_of_it(const GoneName& name) {
        const auto& imports = facts_.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = facts_.str(imports.spec[i]);
            bool star = spec.ends_with('*') || spec.ends_with("._");
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts_.str(imports.bound_names[imports.first_bound[i] + k]);
                star = star || bound == "*" || bound == ".";
            }
            if (star && brought_.by(file_, i, name)) {
                return true;
            }
        }
        return false;
    }

    /// `x.delta`, `x::delta`.
    bool behind(const GoneName& name, std::uint32_t ref) {
        if (name.member && moved(name)) {
            return false; // a value has it wherever its type is written
        }
        const auto receiver = facts_.str(facts_.refs.receiver[ref]);
        const auto last = last_part(receiver);
        const auto rows = binding(first_part(receiver));
        const bool ours = !name.owner.empty() && !moved(name) && last == name.owner;
        if (!name.member) {
            const bool of_its_module =
                ours || (!name.package.empty() && last == last_part(name.package)) ||
                spec_names(receiver, name.told.path) ||
                (!name.since.empty() && spec_names(receiver, name.since)) || brings(rows, name);
            if (of_its_module || !name.anywhere) {
                return of_its_module;
            }
        }
        if (ours) {
            return true;
        }
        if (self_word(receiver, record_.language())) {
            return in_its_type(name, ref);
        }
        const auto type = type_of(ref);
        if (!type.empty() && !name.owner.empty()) {
            return related_types(snap_, last_part(type), name.owner);
        }
        if (is_scope(last) && !name.owner.empty()) {
            return related_types(snap_, last, name.owner); // `Purse.open`
        }
        // Not `os.open()` of a module that is not of this workspace.
        return rows.empty() || !std::ranges::all_of(rows, [&](std::uint32_t import) {
                   return brought_.outside(record_.language(),
                                           facts_.str(facts_.imports.spec[import]));
               });
    }

    /// The type that the facts give the receiver of `ref`, by its name; "" for none.
    std::string_view type_of(std::uint32_t ref) const {
        const auto& refs = facts_.refs;
        const auto type = analysis::extract::held(facts_.str(refs.receiver_type[ref])).type;
        return refs.receiver_via[ref] == analysis::extract::TypeVia::type &&
                       type != analysis::extract::kUndecided &&
                       !type.starts_with(analysis::extract::kLocalType)
                   ? analysis::extract::untagged(type)
                   : std::string_view{};
    }

    /// Whether a type or a module here is called `name`.
    bool is_scope(std::string_view name) const {
        const auto& t = snap_.symbols();
        return std::ranges::any_of(snap_.exact(name), [&](Row row) {
            const auto kind = t.kind[row];
            return t.name(row) == name &&
                   (analysis::graph::names_type(kind) ||
                    kind == analysis::graph::NodeKind::module) &&
                   speech(t.language(row)) == speech(record_.language());
        });
    }

    /// Whether a type around `ref` is the one that had it, or one is built on the other.
    bool in_its_type(const GoneName& name, std::uint32_t ref) const {
        const auto& defs = facts_.defs;
        for (auto d = facts_.refs.enclosing[ref]; d != kNone; d = defs.parent[d]) {
            const bool outside = defs.kind[d] == DefKind::method && defs.parent[d] == kNone;
            const auto type = analysis::extract::names_type(defs.kind[d]) ? facts_.str(defs.name[d])
                              : outside ? owner_part(facts_.str(defs.qualified_name[d]))
                                        : std::string_view{};
            if (!type.empty() &&
                (name.owner.empty() ? name.anywhere : related_types(snap_, type, name.owner))) {
                return true;
            }
        }
        return false;
    }

    /// Whether it is a variable of a function there. False where that is not read: the file changed
    /// since, or it is past the budget.
    bool local(std::string_view name, std::uint32_t ref) {
        if (!asked_) {
            asked_ = true;
            const auto path = core::path_from_utf8(record_.path);
            if (!workspace::over_index_limit(root_ / path)) { // else it is not what was indexed
                const auto file = core::MappedFile::open_beneath(root_, path);
                text_ = file ? std::string(file.value().view()) : std::string();
            }
            if (core::hash128(text_) == record_.content && budget_.take(text_.size())) {
                syntax_ = std::make_unique<NameSyntax>(
                    snap_.read_places(), record_.path, *language_, snap_.languages(), text_,
                    record_.content, facts_, std::stop_token{}, record_.extracted->prose());
            }
        }
        if (!syntax_) {
            return false;
        }
        const analysis::parse::TimeLimit limit(kNamesTime);
        const auto at = identifier_in(text_, facts_.refs.range[ref].bytes, name);
        const auto place = syntax_->at(at.begin, at.end);
        return !analysis::parse::TimeLimit::reached() && place.kind == NamePlace::Kind::local &&
               !place.loaded;
    }

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::uint32_t file_;
    const FileRecord& record_;
    const FileFacts& facts_;
    const analysis::parse::Language* language_;
    Brought& brought_;
    ParseBudget& budget_;
    std::map<std::string, ProvenOf, std::less<>> proven_; // by name, which it borrows
    bool asked_ = false;
    std::string text_; // once asked
    std::unique_ptr<NameSyntax> syntax_;
};

} // namespace

bool find_uses(const IndexSnapshot& snap, const std::filesystem::path& root,
               std::span<GoneName> names, const std::function<bool()>& expired) {
    analysis::FlatMap<std::string_view, std::vector<GoneName*>> called;
    for (GoneName& each : names) {
        called[each.name].push_back(&each);
    }
    Brought brought(snap, root);
    ParseBudget budget(named_parses);
    bool every_file = true;
    for (std::uint32_t file = 0; file < snap.files().size() && !names.empty(); ++file) {
        if (expired && expired()) {
            every_file = false;
            break;
        }
        const auto& record = *snap.files()[file];
        if (record.is_config() || analysis::index::is_document(record.language()) ||
            std::ranges::none_of(called, [&](const auto& each) {
                return analysis::extract::may_have(record.extracted->beside().words, each.first);
            })) {
            continue;
        }
        const auto& facts = record.extracted->facts();
        const auto node_of = [&, file](std::uint32_t def) {
            return def == kNone ? snap.file_node(file)
                                : snap.row_node(snap.rows_of_file(file)[def]);
        };
        Writer writer(snap, root, file, brought, budget);
        const auto add = [&](GoneName& name, std::uint32_t scope, std::uint32_t line) {
            name.told.uses.push_back({.user = node_of(scope), .file = file, .line = line});
        };
        const auto look = [&](std::string_view written, std::uint32_t ref) {
            const auto found = called.find(written);
            if (found == called.end()) {
                return;
            }
            for (GoneName* const name : found->second) {
                if (speech(name->language) == speech(record.language()) &&
                    writer.may_mean(*name, ref)) {
                    add(*name, facts.refs.enclosing[ref], facts.refs.range[ref].start_line);
                }
            }
        };
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            const auto written = facts.written(i);
            look(written, i);
            if (facts.refs.context[i] == RefContext::write && facts.refs.receiver[i].length != 0) {
                look(std::string(written) + "=", i); // Ruby's `till.total = 1` calls `total=`
            }
        }
        for (std::uint32_t p = 0; p < facts.params.size(); ++p) { // `def test_total(store)`
            const auto found = called.find(facts.str(facts.params.name[p]));
            for (std::size_t n = 0; found != called.end() && n < found->second.size(); ++n) {
                GoneName& name = *found->second[n];
                if (name.provider && speech(name.language) == speech(record.language())) {
                    const auto owner = facts.params.owner[p];
                    add(name, owner, facts.defs.name_range[owner].start_line);
                }
            }
        }
    }
    for (GoneName& name : names) {
        auto& uses = name.told.uses;
        std::ranges::sort(
            uses, {}, [](const GoneUse& use) { return std::tuple(use.file, use.line, use.user); });
        const auto again = std::ranges::unique(uses);
        uses.erase(again.begin(), again.end());
    }
    return every_file;
}

} // namespace ulsp::indexer
