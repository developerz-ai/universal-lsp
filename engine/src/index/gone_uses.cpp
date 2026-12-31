#include "index/gone_uses.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/gone_imports.hpp"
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
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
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
        if (!import && proven(name, ref)) {
            return false;
        }
        return refs.receiver[ref].length != 0 && !import ? behind(name, ref)
                                                         : bare(name, ref, import);
    }

private:
    /// Whether it is proven to mean something, which is here then, and that is no overload of
    /// `name`: a call that meant what is gone means that one since, or fails.
    bool proven(const GoneName& name, std::uint32_t ref) {
        const auto at = proven_.try_emplace(name.name, snap_, file_, name.name).first;
        const auto& meant = at->second.of(ref, facts_.refs.enclosing[ref]);
        return !meant.empty() && !std::ranges::all_of(meant, [&](std::uint32_t node) {
            return std::ranges::find(name.beside, snap_.graph().canonical(node)) !=
                   name.beside.end();
        });
    }

    /// The statements that bind `name` where `ref` is, or take what is called so.
    std::vector<std::uint32_t> binding(std::string_view name, std::uint32_t ref) const {
        const auto& imports = facts_.imports;
        const auto at = facts_.refs.range[ref].bytes.begin;
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto first = imports.first_bound[i];
            bool binds = imports.bound_count[i] == 0 && record_.language() == "go" &&
                         spec_names(facts_.str(imports.spec[i]), std::string(name) + ".go");
            for (auto k = first; k < first + imports.bound_count[i]; ++k) {
                const auto seen = imports.bound_visible[k];
                if (!seen.empty() && (at < seen.begin || seen.end <= at)) {
                    continue; // another function's own
                }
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
        if (import) { // its own statement alone: another may bind the name to something else
            const auto at = facts_.refs.range[ref].bytes.begin;
            const auto& ranges = facts_.imports.range;
            bool own = false;
            for (std::uint32_t i = 0; i < ranges.size(); ++i) {
                if (ranges[i].bytes.begin <= at && at < ranges[i].bytes.end) {
                    own = true;
                    if (brought_.by(file_, i, name)) {
                        return true;
                    }
                }
            }
            if (own) {
                return false;
            }
        }
        const auto rows = binding(name.name, ref);
        if (!rows.empty() || import) {
            return brings(rows, name);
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
        const auto rows = binding(first_part(receiver), ref);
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

/// The definitions of its whole name where `name` stood, which may be it or overloads of it.
std::vector<std::uint32_t> standing(const IndexSnapshot& snap, const GoneName& name) {
    std::vector<std::uint32_t> out;
    if (name.told.certain || name.anywhere) {
        return out;
    }
    const auto& t = snap.symbols();
    for (const Row row : snap.exact(name.name)) {
        if (t.qualified_name(row) == name.told.name && name.was_in(t.path(row))) {
            out.push_back(snap.graph().canonical(snap.row_node(row)));
        }
    }
    return out;
}

/// Whether a test framework calls `def`, and gives it what its parameters are called.
bool is_given(const FileFacts& facts, std::uint32_t def) {
    return std::ranges::find(facts.tests.def, def) != facts.tests.def.end();
}

} // namespace

bool find_uses(const IndexSnapshot& snap, const std::filesystem::path& root,
               std::span<GoneName> names, const std::function<bool()>& expired) {
    analysis::FlatMap<std::string_view, std::vector<GoneName*>> called;
    for (GoneName& each : names) {
        called[each.name].push_back(&each);
        each.beside = standing(snap, each);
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
        // `import { alpha as beta } from "./till"`, where no reference is called `alpha`.
        for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
            const auto first = facts.imports.first_bound[i];
            const auto end = std::min<std::size_t>(first + facts.imports.bound_count[i],
                                                   facts.imports.exported_names.size());
            for (std::size_t k = first; k < end; ++k) {
                const auto taken = facts.str(facts.imports.exported_names[k]);
                const auto found = called.find(taken);
                if (found == called.end() || taken == facts.str(facts.imports.bound_names[k])) {
                    continue;
                }
                for (GoneName* const name : found->second) {
                    if (speech(name->language) == speech(record.language()) &&
                        brought.by(file, i, *name)) {
                        add(*name, kNone, facts.imports.range[i].start_line);
                    }
                }
            }
        }
        for (std::uint32_t p = 0; p < facts.params.size(); ++p) { // `def test_total(store)`
            const auto found = called.find(facts.str(facts.params.name[p]));
            const auto owner = facts.params.owner[p];
            for (std::size_t n = 0; found != called.end() && n < found->second.size(); ++n) {
                GoneName& name = *found->second[n];
                if (name.provider && speech(name.language) == speech(record.language()) &&
                    is_given(facts, owner)) {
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
