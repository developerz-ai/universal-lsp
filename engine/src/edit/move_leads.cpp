#include "edit/move_leads.hpp"

#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {

using analysis::extract::FileFacts;
using analysis::resolve::ImportFiles;
using analysis::resolve::ImportText;

std::string_view path_in(std::string_view spec, ImportStyle style) {
    return style == ImportStyle::script ? spec.substr(0, spec.find('?')) : spec;
}

std::optional<std::string> python_path(std::string_view importer, std::string_view spec) {
    const auto dots = std::min(spec.find_first_not_of('.'), spec.size());
    std::string up;
    for (std::size_t i = 1; i < dots; ++i) {
        up += "../";
    }
    std::string rest(spec.substr(dots));
    std::ranges::replace(rest, '.', '/');
    return joined(directory_of(importer), up + rest);
}

std::optional<std::string> place_of(std::string_view importer, std::string_view spec,
                                    ImportStyle style) {
    return style == ImportStyle::python ? python_path(importer, spec)
                                        : joined(directory_of(importer), path_in(spec, style));
}

ImportText Leads::text_of(const FileFacts& facts, std::uint32_t row, std::string_view importer,
                          std::span<const std::string_view> taken) {
    return {.language = import_language(facts.language),
            .importer = importer,
            .spec = facts.str(facts.imports.spec[row]),
            .taken = taken,
            .angled = analysis::resolve::is_angled(facts, row),
            .facts = &facts};
}

Lead Leads::lead(const ImportFiles& files, ImportText text, ImportStyle style, bool by_path) {
    text.spec = path_in(text.spec, style);
    // A component's script may be TypeScript, where `./till.js` is till.ts.
    std::string typed;
    if (style == ImportStyle::script && import_style(text.facts->language) == style &&
        text.facts->language != "typescript" && text.facts->language != "tsx" &&
        text.facts->language != "javascript") {
        typed = std::string(text.importer) + ".ts";
        text.importer = typed;
    }
    Lead out{files.named(text), {}};
    if (out.files.empty() && by_path) {
        out.at = place_of(text.importer, text.spec, style).value_or("");
    }
    return out;
}

/// `./till` is of a place. So is `till` where a file that is not indexed is beside the importer.
bool Leads::by_path(std::string_view importer, std::string_view spec, ImportStyle style) const {
    if (spec.starts_with('.')) {
        return true;
    }
    if (style != ImportStyle::include && style != ImportStyle::path) {
        return false;
    }
    const auto path = joined(directory_of(importer), spec);
    std::error_code ignored;
    return path && !path->empty() &&
           std::filesystem::exists(root_ / core::path_from_utf8(*path), ignored);
}

Lead Leads::expected(const Lead& was) const {
    Lead out;
    for (const auto& file : was.files) {
        out.files.push_back(now(file));
    }
    std::ranges::sort(out.files);
    out.at = was.at.empty() ? "" : now(was.at);
    return out;
}

bool Leads::same(Lead is, const Lead& due, const ImportText& text, ImportStyle style) const {
    const auto before = is.files.size();
    std::erase_if(is.files, [&](const std::string& file) {
        return std::ranges::find(due.files, file) == due.files.end() && layouts_.before.has(file) &&
               std::ranges::any_of(layouts_.moves, [&](const PathMove& move) {
                   const std::vector<PathMove> back{{move.to, move.from}};
                   const auto old = path_after(back, file);
                   return old != file && !layouts_.before.has(old);
               });
    });
    if (is.files.empty() && before != 0 && !due.at.empty()) {
        is.at = place_of(text.importer, text.spec, style).value_or("");
    }
    return is == due;
}

/// Whether a compiler reads the text as the resolver does, which forgives more.
bool Leads::reads(std::string_view spec, std::string_view importer, const Lead& was, const Lead& is,
                  ImportStyle style) const {
    const bool as_it_was = was.files == is.files && now(importer) == importer;
    if (as_it_was || was.files.size() != 1 || is.files.size() != 1) {
        return true;
    }
    if (style == ImportStyle::script) {
        const auto path = path_in(spec, style);
        return !script_names(path, was.files[0]) || script_names(path, is.files[0]);
    }
    return style != ImportStyle::include ||
           include_way(spec, now(importer), is.files[0], layouts_.project_after) <=
               include_way(spec, importer, was.files[0], layouts_.project);
}

std::string Leads::parted(const Lead& was) const {
    if (was.files.size() != 1) {
        return {};
    }
    const auto& declarations = was.files.front();
    const auto dot = declarations.rfind(".d.");
    if (dot == std::string::npos) {
        return {};
    }
    for (const std::string_view ending : {".js", ".jsx", ".mjs", ".cjs"}) {
        const auto script = declarations.substr(0, dot).append(ending);
        if (layouts_.before.has(script) && declarations_of(script) == declarations &&
            declarations_of(now(script)) != now(declarations)) {
            auto why = "its types are in " + declarations;
            why.append(" and its code in ").append(script).append(", and one of them moves");
            return why;
        }
    }
    return {};
}

namespace {

/// PHP's `use` names a class, and a class is found by what is declared (place_refusal).
bool of_a_file(const FileFacts& facts, std::span<const std::string_view> taken) {
    return facts.language != "php" || taken.empty() ||
           std::ranges::find(taken, "__DIR__") != taken.end();
}

} // namespace

std::vector<Stale> Leads::stale_in(const FileFacts& facts, std::string_view importer,
                                   ImportStyle style) const {
    std::vector<Stale> out;
    const auto there = now(importer);
    for (std::uint32_t row = 0; row < facts.imports.size(); ++row) {
        const auto taken = analysis::resolve::taken_names(facts, row);
        const auto text = text_of(facts, row, importer, taken);
        if (text.spec.empty() || !of_a_file(facts, taken)) {
            continue;
        }
        const bool place = there != importer && by_path(importer, text.spec, style);
        auto was = lead(layouts_.before, text, style, place || text.spec.starts_with('.'));
        if (auto why = style == ImportStyle::script ? parted(was) : std::string{}; !why.empty()) {
            out.push_back({row, std::move(was), {}, std::move(why)});
            continue;
        }
        auto due = expected(was);
        auto then = text;
        then.importer = there;
        const auto is = lead(layouts_.after, then, style, !due.at.empty());
        if (same(is, due, then, style) && reads(text.spec, importer, was, is, style)) {
            std::string what;
            const auto fit = names_.fit(text, style, was, what);
            if (fit != MovedNames::Fit::none) {
                out.push_back(
                    {row, std::move(was), std::move(due),
                     "nothing that is read here says where `" + std::string(text.spec) +
                         "` leads, and " + what + " fits",
                     fit == MovedNames::Fit::does ? Stale::What::broken : Stale::What::may_be});
            }
            continue;
        }
        std::string why;
        auto what = Stale::What::broken;
        if (was.none() || (was.files.empty() && due.at == was.at && there == importer)) {
            // Written ahead of the move, it names the file by its new path. One word, or an
            // include in `<>`, may be a library's.
            if (there == importer && !text.angled &&
                text.spec.find_first_of("./") != std::string_view::npos) {
                what = Stale::What::ahead;
            }
            why = "it names no file of the workspace, and would name " + is.files.front();
        }
        out.push_back({row, std::move(was), std::move(due), std::move(why), what});
    }
    return out;
}

} // namespace ulsp::edit::detail
