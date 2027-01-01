#include "index/indexed_rust.hpp"

#include "index/index_layout.hpp"

#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::graph::NodeKind;
using analysis::resolve::RustLinks;
using analysis::resolve::RustTaken;
using analysis::resolve::SymRef;

class IndexedRust::Files final : public analysis::resolve::RustFiles {
public:
    Files(std::uint32_t own, const FileFacts* facts) : own_(own), own_facts_(facts) {}

    void of(const IndexSnapshot* snap) noexcept { snap_ = snap; }

    const FileFacts* facts(std::uint32_t file) override {
        const auto& record = *snap_->files()[file];
        return record.language() != "rust"             ? nullptr
               : own_facts_ != nullptr && file == own_ ? own_facts_
                                                       : &record.extracted->surface();
    }

    std::string_view path(std::uint32_t file) override { return snap_->files()[file]->path; }

    std::optional<std::uint32_t> file(std::string_view path) override {
        return snap_->file_index(path);
    }

    const analysis::resolve::RustCrates& crates() override {
        return snap_->layout().rust_crates(snap_->files());
    }

    std::vector<SymRef> macros(std::string_view name) override {
        const auto& t = snap_->symbols();
        std::vector<SymRef> out;
        for (const auto row : snap_->exact(name)) {
            if (t.name(row) == name && t.kind[row] == NodeKind::macro &&
                t.language(row) == "rust" && snap_->row_file(row) != own_) {
                out.push_back({snap_->row_file(row), snap_->row_def(row)});
            }
        }
        for (std::uint32_t d = 0; own_facts_ != nullptr && d < own_facts_->defs.size(); ++d) {
            if (own_facts_->defs.kind[d] == analysis::extract::DefKind::macro &&
                own_facts_->str(own_facts_->defs.name[d]) == name) {
                out.push_back({own_, d});
            }
        }
        return out;
    }

private:
    const IndexSnapshot* snap_ = nullptr; // whoever asks
    std::uint32_t own_;
    const FileFacts* own_facts_; // null: of no file
};

IndexedRust::IndexedRust() : files_(std::make_unique<Files>(kNoIndex, nullptr)) {}

IndexedRust::IndexedRust(std::uint32_t own, const FileFacts& facts)
    : files_(std::make_unique<Files>(own, &facts)) {}

IndexedRust::~IndexedRust() = default;

template <class Question>
auto IndexedRust::ask(const IndexSnapshot& snap, const Question& question) {
    const std::scoped_lock lock(mutex_);
    files_->of(&snap);
    // Not put back by one that throws: it is in the middle of a walk.
    auto links = std::exchange(links_, nullptr);
    if (!links || links->kept() > most_kept) {
        links = std::make_unique<RustLinks>(*files_);
    }
    auto out = question(*links);
    links_ = std::move(links);
    return out;
}

RustTaken IndexedRust::taken(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t row,
                             std::string_view name, std::optional<std::uint32_t> place) {
    return ask(snap, [&](RustLinks& links) { return links.taken(file, row, name, place); });
}

RustTaken IndexedRust::bound(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t row,
                             std::string_view name) {
    return ask(snap, [&](RustLinks& links) { return links.bound(file, row, name); });
}

RustTaken IndexedRust::reached(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t module,
                               std::uint32_t at, std::string_view path) {
    return ask(snap, [&](RustLinks& links) { return links.reached(file, module, at, path); });
}

std::uint16_t IndexedRust::edition(const IndexSnapshot& snap, std::uint32_t file) {
    return ask(snap, [&](RustLinks& links) { return links.edition(file); });
}

} // namespace ulsp::indexer
