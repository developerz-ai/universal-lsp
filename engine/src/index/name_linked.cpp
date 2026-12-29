// Which definition an import statement takes, where the language says it exactly: ECMAScript by the
// links between modules, Rust by its paths, others by the whole name (FileNames::linked). By the
// definition and not by its file and name, for a file may have several of one name: `make` beside
// `Button.make`. The rest is asked of the files that a statement names (name_handed_on.cpp).
#include "analysis/resolve/rust_taken.hpp"
#include "engine/index/queries.hpp"
#include "index/index_layout.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;
using analysis::extract::RefContext;
using analysis::graph::NodeKind;

namespace {

class IndexedRust final : public analysis::resolve::RustFiles {
public:
    IndexedRust(const IndexSnapshot& snap, std::uint32_t own, const FileFacts& facts)
        : snap_(snap), own_(own), facts_(facts) {}

    /// Of a file that is one of Rust.
    const FileFacts& of(std::uint32_t file) const {
        return file == own_ ? facts_ : snap_.files()[file]->extracted->surface();
    }

    const FileFacts* facts(std::uint32_t file) override {
        return snap_.files()[file]->language() == "rust" ? &of(file) : nullptr;
    }

    std::string_view path(std::uint32_t file) override { return snap_.files()[file]->path; }

    std::optional<std::uint32_t> file(std::string_view path) override {
        return snap_.file_index(path);
    }

    const analysis::resolve::RustCrates& crates() override {
        return snap_.layout().rust_crates(snap_.files());
    }

    std::vector<analysis::resolve::SymRef> exported_macros(std::string_view name) override {
        const auto& t = snap_.symbols();
        std::vector<analysis::resolve::SymRef> out;
        for (const auto row : snap_.exact(name)) {
            if (t.name(row) == name && t.kind[row] == NodeKind::macro &&
                t.language(row) == "rust") {
                const auto file = snap_.row_file(row);
                const auto def = snap_.row_def(row);
                if ((of(file).defs.modifiers[def] & analysis::extract::modifier::exported) != 0) {
                    out.push_back({file, def});
                }
            }
        }
        return out;
    }

private:
    const IndexSnapshot& snap_;
    std::uint32_t own_;
    const FileFacts& facts_;
};

bool is_module(const IndexSnapshot& snap, const NameSubject& subject) {
    return snap.symbols().kind[snap.graph().ref(subject.nodes.front()).row] == NodeKind::module;
}

} // namespace

bool links_exactly(std::string_view language) {
    return is_script(language) || says_whole_names(language) || language == "rust";
}

/// What several definitions come to that one statement takes.
class FileNames::Tally {
public:
    Tally(const IndexSnapshot& snap, const NameSubject& subject) : snap_(snap), subject_(subject) {}

    void add(std::uint32_t file, std::uint32_t def) {
        const auto part = std::ranges::find_if(subject_.parts(), [&](const SymbolPart& each) {
            return snap_.row_file(each.row) == file && snap_.row_def(each.row) == def;
        });
        if (part == subject_.parts().end()) {
            another_ = true;
        } else {
            add(*part);
        }
    }

    void add(const SymbolPart& part) {
        (part.proven || subject_.has_node(snap_.row_node(part.row)) ? ours_ : doubt_) = true;
    }

    void add_another() { another_ = true; }

    bool ours() const { return ours_; }

    /// `untold`: or something else.
    std::optional<Has> all(bool untold) const {
        if (doubt_ || (untold && another_ && !ours_)) {
            return Has::untold; // `run.js` beside `run.d.ts`
        }
        return ours_ && (another_ || untold) ? std::optional(Has::either)
               : ours_                       ? std::optional(Has::subject)
               : another_                    ? std::optional(Has::another)
                                             : std::nullopt;
    }

private:
    const IndexSnapshot& snap_;
    const NameSubject& subject_;
    bool ours_ = false;
    bool another_ = false;
    bool doubt_ = false;
};

const Exports& FileNames::exported(std::uint32_t import, std::uint32_t at) {
    const auto [known, fresh] = exported_.try_emplace(at);
    if (!fresh) {
        return known->second;
    }
    auto& out = known->second;
    const auto& language = language_->id();
    const auto& imports = facts_->imports;
    if (is_script(language)) {
        const auto item = exported_item(*facts_, import, at);
        out = ScriptExports(snap_, words_.root())
                  .of(*facts_, file_, import, item.empty() ? kWholeModule : item);
    } else if (language == "rust") {
        IndexedRust files(snap_, file_, *facts_);
        const auto taken = rust_bound(files, file_, import, facts_->str(imports.bound_names[at]));
        for (const auto& ref : taken.spaces) {
            out.found.emplace(ref.file, ref.def);
        }
        out.unnamed = taken.untold;
    } else {
        const auto spec = whole_spec(import);
        for (const Row row : named_whole(snap_, last_part(spec), language, spec)) {
            out.found.emplace(snap_.row_file(row), snap_.row_def(row));
        }
    }
    return out;
}

std::string FileNames::whole_spec(std::uint32_t import) const {
    const auto spec = facts_->str(facts_->imports.spec[import]);
    return language_->id() == "elixir"
               ? module_named(spec, facts_->imports.range[import].bytes.begin)
               : std::string(spec);
}

bool FileNames::from_its_file(const NameSubject& subject, std::string_view name,
                              std::string_view there, std::uint32_t begin) {
    const auto rows = binding(name, begin);
    if (rows.size() != 1) {
        return false;
    }
    const auto import = rows.front();
    const auto& imports = facts_->imports;
    const auto& files = targets(import, true);
    const bool its = files.size() == 1 && subject.in_file(files.front());
    for (std::uint32_t k = 0; k < imports.bound_count[import]; ++k) {
        const auto at = imports.first_bound[import] + k;
        if (facts_->str(imports.bound_names[at]) != name) {
            continue;
        }
        if (links_exactly(language_->id())) { // through whatever hands it on
            if (name == subject.name && name == there) {
                return called(subject, import) == Has::subject;
            }
            const auto& bound = exported(import, at);
            if (is_script(language_->id()) || !bound.found.empty()) {
                return !bound.unnamed && !bound.assumed && !bound.found.empty() &&
                       std::ranges::all_of(
                           bound.found, [&](const Exported& each) { return holds(each, subject); });
            }
        }
        const auto item = facts_->str(imports.exported_names[at]);
        return its && (there.empty() || item.empty() || item == there); // `import open as run`
    }
    return its;
}

/// Whether the module or type `each` is what the subject is declared in.
bool FileNames::holds(const Exported& each, const NameSubject& subject) const {
    const auto [file, def] = each;
    auto around = std::string_view(subject.qualified);
    around.remove_suffix(std::min(around.size(), subject.name.size()));
    around = around.substr(0, around.find_last_not_of(".:\\") + 1);
    const auto& facts = snap_.files()[file]->extracted->surface();
    return subject.in_file(file) &&
           (def == kNone ? around.empty() : facts.str(facts.defs.qualified_name[def]) == around);
}

/// Whether definition `row` stands in a `declare module` that is of a module asked of its name:
/// `./store` is another file in each folder.
bool FileNames::augments(Row row, const Exports& exports) {
    const auto file = snap_.row_file(row);
    const auto& facts = snap_.files()[file]->extracted->surface();
    const auto module = facts.ambient_module(snap_.row_def(row));
    if (module == kNone || facts.defs.parent[snap_.row_def(row)] != module) {
        return false;
    }
    const std::string spec(facts.str(facts.defs.name[module]));
    const std::string name(snap_.symbols().name(row));
    const auto files = NamedFiles(snap_, file, words_.root()).of(spec);
    return files.empty() ? !spec.starts_with('.') && exports.away.contains({spec, name})
                         : std::ranges::any_of(files, [&](std::uint32_t each) {
                               return exports.asked.contains({each, name});
                           });
}

std::optional<Has> FileNames::linked_as(const NameSubject& subject, std::uint32_t import,
                                        std::uint32_t at) {
    if (without_a_name(*facts_, import, at)) {
        return std::nullopt;
    }
    const auto& exports = exported(import, at);
    Tally tally(snap_, subject);
    for (const auto& [file, def] : exports.found) {
        tally.add(file, def);
    }
    const auto& t = snap_.symbols();
    const auto of_a_module = [&](Row each) {
        return t.parent[each] != kNoIndex && t.kind[t.parent[each]] == NodeKind::module &&
               augments(each, exports);
    };
    // What the module itself has goes together with what another file declares for it.
    for (const SymbolPart& part : subject.parts()) {
        if (!tally.ours() && of_a_module(part.row)) {
            tally.add(part);
        }
    }
    if (!tally.ours() && std::ranges::any_of(subject.namesakes(), [&](const Namesake& other) {
            return of_a_module(other.first);
        })) {
        tally.add_another();
    }
    const auto of_the_file = [&](const auto& asked) { return subject.in_file(asked.first); };
    if (exports.assumed && std::ranges::any_of(exports.asked, of_the_file)) {
        return Has::untold; // `const api = { open() {} }; module.exports = api;`
    }
    if (const auto has = tally.all(exports.unnamed)) {
        return has;
    }
    // Nobody said: a module that is not here may have it, unless no import can take the subject.
    const Row row = snap_.graph().ref(subject.nodes.front()).row;
    const Row up = t.parent[row];
    const auto& facts = snap_.files()[snap_.row_file(row)]->extracted->surface();
    const bool handed_out =
        up == kNoIndex || t.name(up) == module_function ||
        facts.defs.parent[snap_.row_def(row)] == facts.ambient_module(snap_.row_def(row)) ||
        t.kind[up] == NodeKind::constant || t.kind[up] == NodeKind::variable;
    if (!handed_out && std::ranges::none_of(exports.asked, of_the_file)) {
        return Has::another;
    }
    return exports.unnamed || subject.member || subject.nested || subject.lexical
               ? std::nullopt
               : std::optional(Has::untold);
}

Has FileNames::said_whole(const NameSubject& subject, std::uint32_t import) {
    const auto& imports = facts_->imports;
    const auto& language = language_->id();
    Tally tally(snap_, subject);
    const auto add = [&](std::string_view spec) {
        for (const Row row : named_whole(snap_, subject.name, language, spec)) {
            tally.add(snap_.row_file(row), snap_.row_def(row));
        }
    };
    // `import shop.{Till, Purse}` is several of one place.
    const auto begin = imports.range[import].bytes.begin;
    for (auto i = import; i < imports.size() && imports.range[i].bytes.begin == begin; ++i) {
        const auto spec = whole_spec(i);
        if (spec.empty()) {
            return Has::untold;
        }
        add(spec);
        if (language == "elixir") { // `import Shop.Till, only: [open: 1]`
            add(spec + "." + subject.name);
        }
    }
    return tally.all(false).value_or(Has::untold);
}

Has FileNames::taken_by_path(const NameSubject& subject, std::uint32_t import,
                             std::optional<std::uint32_t> begin) {
    if (subject.member) {
        return Has::another; // a method is no item
    }
    const auto spec = facts_->str(facts_->imports.spec[import]);
    const auto tree = text_.find(spec, facts_->imports.range[import].bytes.begin);
    const auto place = begin && tree <= *begin && *begin < tree + spec.size()
                           ? std::optional(static_cast<std::uint32_t>(*begin - tree))
                           : std::nullopt;
    IndexedRust files(snap_, file_, *facts_);
    return of_rust(subject, rust_taken(files, file_, import, subject.name, place));
}

Has FileNames::of_rust(const NameSubject& subject,
                       const analysis::resolve::RustTaken& taken) const {
    const IndexedRust files(snap_, file_, *facts_);
    const auto module = [&](const analysis::resolve::SymRef& ref) {
        return ref.def == kNone || files.of(ref.file).defs.kind[ref.def] == DefKind::module;
    };
    // `use crate::time::sleep` takes a function and the module it is in: what the file reaches
    // through that is a use of its own.
    const bool items = !is_module(snap_, subject) && !std::ranges::all_of(taken.defs, module);
    Tally tally(snap_, subject);
    for (const auto& ref : taken.defs) {
        if (!items || !module(ref)) {
            tally.add(ref.file, ref.def);
        }
    }
    if (taken.outside) {
        tally.add_another();
    }
    return tally.all(taken.untold).value_or(Has::untold);
}

std::optional<Has> FileNames::linked(const NameSubject& subject, std::uint32_t import) {
    const auto [known, fresh] = linked_.try_emplace({&subject, import});
    if (!fresh) {
        return known->second;
    }
    const auto& language = language_->id();
    if (says_whole_names(language)) {
        return known->second = said_whole(subject, import);
    }
    if (language == "rust") {
        return known->second = taken_by_path(subject, import, std::nullopt);
    }
    if (language == "python" && (subject.member || subject.nested)) {
        return known->second = Has::another; // a module has what stands at its top
    }
    const auto& imports = facts_->imports;
    for (std::uint32_t k = 0; is_script(language) && k < imports.bound_count[import]; ++k) {
        const auto at = imports.first_bound[import] + k;
        if (facts_->str(imports.bound_names[at]) == subject.name ||
            facts_->str(imports.exported_names[at]) == subject.name) {
            if (const auto has = linked_as(subject, import, at)) {
                known->second = known->second.value_or(*has) == *has ? *has : Has::either;
            }
        }
    }
    return known->second;
}

std::optional<Has> FileNames::called(const NameSubject& subject, std::uint32_t import) {
    const auto has = linked(subject, import);
    if (has != Has::either || language_->id() != "rust") {
        return has;
    }
    const auto [known, fresh] = called_.try_emplace({&subject, import});
    if (fresh) {
        IndexedRust files(snap_, file_, *facts_);
        known->second = of_rust(subject, rust_bound(files, file_, import, subject.name));
    }
    return known->second;
}

Has FileNames::takes(const NameSubject& subject, const NamePlace& place, std::uint32_t begin,
                     std::uint32_t end) {
    const auto import = import_at(begin, end);
    if (!import || !links_exactly(language_->id())) {
        return handed(subject, place, begin, end);
    }
    const auto rest = text_.substr(std::min<std::size_t>(end, text_.size()));
    if (rest.starts_with('.') || rest.starts_with('\\')) {
        return Has::untold; // `import open.Till.open`: a package
    }
    if (rest.starts_with("::") && !subject.type && !is_module(snap_, subject)) {
        return Has::another; // `use crate::open::Till`: nothing else has items
    }
    const auto has = linked(subject, *import).value_or(Has::untold);
    // `use {a::Till, b::Till as Other}` has one of each.
    return language_->id() == "rust" && has == Has::either ? taken_by_path(subject, *import, begin)
                                                           : has;
}

std::optional<bool> FileNames::by_use(const NameSubject& subject, const NamePlace& place,
                                      std::uint32_t begin, std::uint32_t end) {
    if (language_->id() != "rust" || !import_at(begin, end)) {
        return std::nullopt;
    }
    const auto has = takes(subject, place, begin, end);
    return has == Has::subject || has == Has::another ? std::optional(has == Has::subject)
                                                      : std::nullopt;
}

bool FileNames::may_bind(const NameSubject& subject, std::uint32_t import, bool stated) {
    const auto has = stated ? linked(subject, import) : called(subject, import);
    if (has == Has::subject || has == Has::another) {
        return has == Has::subject;
    }
    // A module that is not here may have it, and what a file calls so for itself alone is not it.
    const auto& language = language_->id();
    return has && (language == "elixir" || !says_whole_names(language))
               ? !outside(facts_->str(facts_->imports.spec[import]))
               : brings(subject, import);
}

bool FileNames::used_through(const NameSubject& subject, std::uint32_t import, bool either) {
    const auto& refs = facts_->refs;
    const auto& imports = facts_->imports;
    if ((imports.reexport[import] != 0 && is_script(language_->id())) || subject.in_file(file_)) {
        return false; // it binds nothing here, or the bare name is the file's own
    }
    // Kotlin's `cart.total()` of `fun Cart.total()` is by the import as well.
    const bool extension =
        subject.language == "kotlin" && !subject.owner.empty() &&
        snap_.symbols().parent[snap_.graph().ref(subject.nodes.front()).row] == kNoIndex;
    bool ours = false;
    for (const auto& [begin, ref] : references(subject.name).at) {
        if (refs.context[ref] == RefContext::import || refs.keyword_owner(ref) != nullptr ||
            (refs.receiver[ref].length != 0 && !extension)) {
            continue;
        }
        const auto rows = binding(subject.name, begin);
        if (rows.size() != 1 ||
            imports.range[rows.front()].bytes.begin != imports.range[import].bytes.begin) {
            continue;
        }
        // `import static gen.Low.open` where `open()` is what the class has from its base.
        if (subject.member && language_->rules().receivers.implicit_self &&
            std::ranges::any_of(types_around(begin),
                                [&](std::string_view type) { return related(type, subject); })) {
            continue;
        }
        const Reach there = reach_of(subject, ref);
        if (there.unsure || (there.single ? there.proven == 0 : there.ways > 1 && !as_indexed())) {
            if (either) {
                return false; // it may be the other one's
            }
            continue;
        }
        if (there.others != 0) {
            return false; // `import static shop.Low.open` is of each `open` that Low has
        }
        ours = ours || there.subject || there.along;
    }
    return ours;
}

} // namespace ulsp::indexer
