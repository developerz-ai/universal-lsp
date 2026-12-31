#include "lsp/files_now.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {

const std::vector<Unsaved>& FilesNow::others() {
    if (!others_) {
        others_ = unsaved_documents(service_, ctx_.folder, snap());
        std::erase_if(*others_, [](const Unsaved& each) { return each.file.has_value(); });
    }
    return *others_;
}

std::optional<std::uint32_t> FilesNow::at(std::string_view path) {
    if (const auto file = snap().file_index(path)) {
        return file;
    }
    const auto& documents = others();
    const auto its = std::ranges::find(documents, path, &Unsaved::relative);
    return its == documents.end()
               ? std::nullopt
               : std::optional(static_cast<std::uint32_t>(
                     snap().files().size() + static_cast<std::size_t>(its - documents.begin())));
}

std::string_view FilesNow::path(std::uint32_t file) {
    return indexed(file) ? std::string_view(snap().files()[file]->path)
                         : others().at(file - snap().files().size()).relative;
}

const ViewPtr& FilesNow::view(std::uint32_t file) {
    const auto [known, fresh] = views_.try_emplace(file);
    if (fresh && !indexed(file)) {
        known->second = others().at(file - snap().files().size()).view;
    } else if (fresh) {
        // One that was made text alone, minified or binary, has nothing of what was indexed.
        known->second = open_view(service_, *ctx_.folder, path(file));
    }
    return known->second;
}

const FileFacts* FilesNow::facts(std::uint32_t file) {
    if (const ViewPtr& shown = view(file)) {
        return &shown->facts(stop_);
    }
    const auto& record = *snap().files()[file];
    return record.is_config() ? nullptr : &record.extracted->surface();
}

Symbol FilesNow::symbol(std::uint32_t file, std::uint32_t def, bool certain) {
    const ViewPtr& shown = view(file);
    const Row row = !indexed(file)     ? kNoRow
                    : shown == nullptr ? snap().rows_of_file(file)[def]
                                       : indexed_row(snap(), file, *shown, def, stop_);
    if (row != kNoRow) {
        return symbol_for_row(service_, ctx_.folder, ctx_.snap, row, certain, stop_);
    }
    const FileFacts& its = shown->facts(stop_);
    return {ctx_.folder,
            nullptr,
            kNoRow,
            shown,
            def,
            certain,
            std::string(its.str(its.defs.name[def]))};
}

Symbol FilesNow::whole(std::uint32_t file) {
    Symbol out{.folder = ctx_.folder, .snap = ctx_.snap, .view = {}, .name = {}};
    if (indexed(file)) {
        out.module = file;
    } else {
        out.view = view(file);
        out.syntax_span = analysis::extract::Span{};
    }
    return out;
}

} // namespace ulsp::lsp::detail
