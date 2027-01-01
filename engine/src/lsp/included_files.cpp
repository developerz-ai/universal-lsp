#include "lsp/included_files.hpp"

#include "analysis/resolve/project_config.hpp"
#include "engine/core/error.hpp"
#include "lsp/unsaved_documents.hpp"

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

using analysis::resolve::ImportFiles;

Includes IncludedFiles::has(std::string_view path, const FileFacts& facts,
                            std::string_view header) {
    Paths seen;
    return follow(path, facts, header, seen);
}

IncludedFiles::Paths IncludedFiles::all(std::string_view path, const FileFacts& facts) {
    Paths seen;
    (void)follow(path, facts, {}, seen); // no file is called ""
    return seen;
}

Includes IncludedFiles::follow(std::string_view path, const FileFacts& facts,
                               std::string_view header, Paths& seen) {
    bool open = false; // something that it includes is not here
    seen.emplace(path);
    std::vector<std::string> next;
    const auto read = [&](std::string_view from, const FileFacts& its) {
        for (std::uint32_t row = 0; row < its.imports.size(); ++row) {
            const auto spec = its.str(its.imports.spec[row]);
            const bool angled = analysis::resolve::is_angled(its, row);
            auto found = files()
                             .named({.language = its.language,
                                     .importer = from,
                                     .spec = spec,
                                     .taken = {},
                                     .angled = angled,
                                     .facts = &its})
                             .files;
            // `<vector>` is the library's, as every header without an ending is.
            const bool of_the_system =
                analysis::resolve::of_the_system(spec) ||
                (angled && spec.find_first_of("./") == std::string_view::npos);
            open = open || (found.empty() && !of_the_system);
            for (std::string& each : found) {
                if (seen.insert(each).second) {
                    next.push_back(std::move(each));
                }
            }
        }
    };
    read(path, facts);
    while (!next.empty()) {
        if (stop_.stop_requested()) {
            throw core::Cancelled("lsp rename", "stopped while includes were followed",
                                  "none: the request was cancelled");
        }
        const std::string file = std::move(next.back());
        next.pop_back();
        if (file == header) {
            return Includes::yes;
        }
        if (const FileFacts* its = facts_of(file)) {
            read(file, *its);
        }
    }
    return open ? Includes::perhaps : Includes::no;
}

const ImportFiles& IncludedFiles::files() {
    if (files_ == nullptr) {
        analysis::resolve::ProjectConfig config(folder_->root.string());
        for (const auto& record : snap_->files()) {
            if (record->is_config()) {
                (void)config.set(record->path, record->config); // one that is broken says nothing
            }
        }
        files_ = std::make_unique<ImportFiles>(snap_->languages(), config);
        for (const auto& record : snap_->files()) {
            files_->add(record->path);
        }
        for (const auto& document : unsaved_documents(service_, folder_, *snap_)) {
            files_->add(document.relative);
        }
    }
    return *files_;
}

const FileFacts* IncludedFiles::facts_of(std::string_view path) {
    if (auto open = open_view(service_, *folder_, path)) {
        shown_.push_back(std::move(open));
        return &shown_.back()->facts(stop_);
    }
    const auto file = snap_->file_index(path);
    return !file || snap_->files()[*file]->is_config()
               ? nullptr
               : &snap_->files()[*file]->extracted->surface();
}

} // namespace ulsp::lsp::detail
