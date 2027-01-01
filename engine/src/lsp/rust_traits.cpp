#include "lsp/rust_traits.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/resolve/rust_crates.hpp"
#include "analysis/resolve/rust_taken.hpp"
#include "index/index_layout.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::resolve::FileId;
using analysis::resolve::RustCrates;
using analysis::resolve::SymRef;

/// The files of Rust.
class Sources final : public analysis::resolve::RustFiles {
public:
    explicit Sources(FilesNow& files) : files_(files) {}

    const FileFacts* facts(FileId file) override {
        const auto* its = files_.facts(file);
        return its != nullptr && its->language == "rust" ? its : nullptr;
    }

    std::string_view path(FileId file) override { return files_.path(file); }

    std::optional<FileId> file(std::string_view path) override { return files_.at(path); }

    const RustCrates& crates() override {
        const auto& snap = files_.snap();
        return snap.layout().rust_crates(snap.files());
    }

    std::vector<SymRef> macros(std::string_view name) override {
        const auto& snap = files_.snap();
        std::vector<SymRef> out;
        for_same_name_rows(snap, name, "rust", [&](Row row) {
            const auto file = snap.row_file(row);
            const ViewPtr& shown = files_.view(file);
            const auto def = shown == nullptr ? snap.row_def(row) : live_def(snap, row, *shown, {});
            if (snap.symbols().kind[row] == analysis::graph::NodeKind::macro && def != kNone) {
                out.push_back({file, def});
            }
            return true;
        });
        return out;
    }

private:
    FilesNow& files_;
};

/// `crate::b::Load` of `impl crate::b::Load<u8> for Store`.
std::string_view trait_path(const Def& method) {
    const auto written = method.facts->receiver_of(method.def);
    return written.substr(0, written.find('<'));
}

/// Whether that may be `trait` by the text of its file alone: by its last word, or that of the
/// `use` which brings that, `use far::Load as Other;`.
bool may_be_called(const Def& method, std::string_view trait) {
    const auto path = trait_path(method);
    if (path.substr(path.rfind(':') + 1) == trait) { // npos + 1 is 0
        return true;
    }
    const FileFacts& facts = *method.facts;
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (auto k = imports.first_bound[i]; k < imports.first_bound[i] + imports.bound_count[i];
             ++k) {
            if (facts.str(imports.bound_names[k]) == path &&
                indexer::has_word(facts.str(imports.spec[i]), trait)) {
                return true;
            }
        }
    }
    return false;
}

/// What import `import` stands in, the `api` of `mod api { pub use crate::far::Load; }`: whoever
/// takes it from there writes that.
std::string_view around_import(const FileFacts& facts, std::uint32_t import) {
    const auto def = enclosing_def(facts, facts.imports.range[import].bytes.begin);
    return def == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[def]);
}

/// Whether the `use`s of both take the same, where they did, and show it to the same.
bool same_uses(const FileFacts& was, const FileFacts& now) {
    const auto& before = was.imports;
    const auto& since = now.imports;
    if (before.size() != since.size()) {
        return false;
    }
    for (std::uint32_t i = 0; i < before.size(); ++i) {
        if (was.str(before.spec[i]) != now.str(since.spec[i]) ||
            was.str(before.restriction[i]) != now.str(since.restriction[i]) ||
            before.reexport[i] != since.reexport[i] ||
            around_import(was, i) != around_import(now, i) ||
            before.bound_count[i] != since.bound_count[i]) {
            return false;
        }
        for (std::uint32_t k = 0; k < before.bound_count[i]; ++k) {
            if (was.str(before.bound_names[before.first_bound[i] + k]) !=
                now.str(since.bound_names[since.first_bound[i] + k])) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

/// What follows them, and keeps what it has worked out.
class RustTraits::Paths {
public:
    explicit Paths(FilesNow& files) : sources_(files), links_(sources_) {}

    analysis::resolve::RustLinks& links() { return links_; }

private:
    Sources sources_;
    analysis::resolve::RustLinks links_; // of them
};

RustTraits::RustTraits(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                       std::stop_token stop)
    : stop_(std::move(stop)), ctx_{folder, {}, snap, std::nullopt}, files_(service, ctx_, stop_),
      paths_(std::make_unique<Paths>(files_)) {}

RustTraits::~RustTraits() = default;

bool RustTraits::in_an_impl(const Def& of) {
    return of.language() == "rust" && !trait_path(of).empty();
}

bool RustTraits::lead_elsewhere(const std::vector<Unsaved>& documents,
                                const indexer::IndexSnapshot& snap, const std::stop_token& stop) {
    return std::ranges::any_of(documents, [&](const Unsaved& each) {
        return each.file &&
               !same_uses(snap.files()[*each.file]->extracted->surface(), each.view->facts(stop));
    });
}

Fit RustTraits::implements(const Def& a, const Def& b) {
    return std::min(of_trait(a, b), of_trait(b, a));
}

Fit RustTraits::of_trait(const Def& method, const Def& required) {
    if (!required.owner || required.owner_kind != analysis::extract::DefKind::interface ||
        !in_an_impl(method)) {
        return Fit::another;
    }
    const Meant& its = meant(method);
    if (std::ranges::any_of(its.traits, [&](const Symbol& each) {
            return same_definition(each, *required.owner);
        })) {
        return its.traits.size() == 1 && !its.untold ? Fit::same : Fit::perhaps;
    }
    // Another file may hand it on by any name: `pub use far::Load as Other;`. What leads there says
    // so, and what leads nowhere is asked about where it is called like the trait.
    return its.untold && may_be_called(method, required.owner->name) ? Fit::perhaps : Fit::another;
}

const RustTraits::Meant& RustTraits::meant(const Def& method) {
    const auto [known, fresh] = known_.try_emplace(key_of(method.symbol));
    Meant& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto file = files_.at(method.path);
    if (!file || files_.view(*file) != method.symbol.view) {
        out.untold = true; // it was edited since, or is in no folder
        return out;
    }
    const FileFacts& facts = *method.facts;
    auto module = facts.defs.parent[method.def];
    while (module != kNone && facts.defs.kind[module] != analysis::extract::DefKind::module) {
        module = facts.defs.parent[module];
    }
    const auto told = paths_->links().reached(
        *file, module, facts.defs.range[method.def].bytes.begin, trait_path(method));
    out.untold = told.untold;
    for (const auto& [in, def] : told.defs) {
        if (def != kNone) { // else a module
            out.traits.push_back(files_.symbol(in, def, true));
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
