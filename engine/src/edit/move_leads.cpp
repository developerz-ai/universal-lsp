#include "edit/move_leads.hpp"

#include "edit/move_path_users.hpp"
#include "edit/python_roots.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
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

std::optional<std::string> place_of(const ImportText& text, ImportStyle style) {
    const auto spec = text.spec.substr(is_from_here(text) ? kHere.size() : 0);
    return style == ImportStyle::python ? python_path(text.importer, spec)
                                        : joined(directory_of(text.importer), path_in(spec, style));
}

namespace {

/// `require_relative "till"` and `__DIR__ . "/till.php"` are of a place, as `./till` is.
bool is_a_place(const ImportText& text) {
    return text.spec.starts_with('.') || text.relative || is_from_here(text);
}

/// `digits` read as a number to the base of 16; nullopt: they are something else.
std::optional<std::uint32_t> hex(std::string_view digits) {
    std::uint32_t value = 0;
    const auto* const end = digits.data() + digits.size();
    const auto read = std::from_chars(digits.data(), end, value, 16);
    return read.ec == std::errc{} && read.ptr == end ? std::optional(value) : std::nullopt;
}

/// What the text `spec` of a string of JavaScript says: `./till` for `./t\u0069ll`.
std::string unescaped(std::string_view spec) {
    std::string out;
    while (!spec.empty()) {
        const auto plain = spec.substr(0, spec.find('\\'));
        out += plain;
        spec.remove_prefix(std::min(plain.size() + 1, spec.size()));
        if (spec.empty()) {
            break; // of the text, or of a string that is none
        }
        const auto close = spec.find('}');
        const bool wide = spec.starts_with("u{") && close != std::string_view::npos;
        const auto digits = wide                  ? spec.substr(2, close - 2)
                            : spec.front() == 'u' ? spec.substr(1, 4)
                            : spec.front() == 'x' ? spec.substr(1, 2)
                                                  : std::string_view{};
        if (const auto code = hex(digits)) {
            core::utf8::append(out, *code);
            spec.remove_prefix(wide ? close + 1 : 1 + digits.size());
        } else {
            out += spec.front();
            spec.remove_prefix(1);
        }
    }
    return out;
}

/// The path that the URL `spec` says: `./a b.js` for `./a%20b.js?v=2#top`.
std::string url_path(std::string_view spec) {
    spec = spec.substr(0, spec.find_first_of("#?", 1)); // `#till` is a name
    std::string out;
    for (std::size_t i = 0; i < spec.size(); ++i) {
        const auto code =
            spec[i] == '%' && i + 2 < spec.size() ? hex(spec.substr(i + 1, 2)) : std::nullopt;
        if (code) {
            out += static_cast<char>(*code);
            i += 2;
        } else {
            out += spec[i];
        }
    }
    return out;
}

} // namespace

std::optional<std::string> cooked_script_path(std::string_view raw) {
    if (raw.find('\\') == raw.npos || raw.find_first_of("%?#") != raw.npos) {
        return std::nullopt;
    }
    std::string out;
    while (!raw.empty()) {
        const auto plain = raw.substr(0, raw.find('\\'));
        out += plain;
        raw.remove_prefix(plain.size());
        if (raw.empty()) {
            break;
        }
        raw.remove_prefix(1);
        const auto end = raw.find('}');
        const bool wide = raw.starts_with("u{") && end != raw.npos && end >= 3 && end <= 8;
        const auto length = raw.starts_with('x') ? 2U : raw.starts_with('u') ? 4U : 0U;
        const auto digits = wide                                 ? raw.substr(2, end - 2)
                            : length != 0 && raw.size() > length ? raw.substr(1, length)
                                                                 : std::string_view{};
        const auto point = hex(digits);
        if (!point || *point < 32 || *point == 127 || *point > 0x10ffff ||
            (*point >= 0xd800 && *point <= 0xdfff)) {
            return std::nullopt;
        }
        core::utf8::append(out, *point);
        raw.remove_prefix(wide ? end + 1 : length + 1);
    }
    if ((!out.starts_with("./") && !out.starts_with("../")) ||
        out.find_first_of("\\%?#") != out.npos) {
        return std::nullopt;
    }
    return out;
}

ImportText Leads::text_of(const FileFacts& facts, std::uint32_t row, std::string_view importer,
                          std::span<const std::string_view> taken) {
    return {.language = import_language(facts.language),
            .importer = importer,
            .spec = facts.str(facts.imports.spec[row]),
            .taken = taken,
            .angled = analysis::resolve::is_angled(facts, row),
            .relative = analysis::resolve::is_relative(facts, row),
            .facts = &facts};
}

Lead Leads::lead(const ImportFiles& files, ImportText text, ImportStyle style, bool by_path) {
    const auto cooked =
        style == ImportStyle::script && text.facts && text.facts->language == "javascript"
            ? cooked_script_path(text.spec)
            : std::nullopt;
    if (cooked) {
        text.spec = *cooked;
    }
    text.spec = path_in(text.spec, style);
    // A component's script may be TypeScript, where `./till.js` is till.ts.
    std::string typed;
    if (style == ImportStyle::script && import_style(text.facts->language) == style &&
        text.facts->language != "typescript" && text.facts->language != "tsx" &&
        text.facts->language != "javascript") {
        typed = std::string(text.importer) + ".ts";
        text.importer = typed;
    }
    auto found = files.named(text);
    Lead out{std::move(found.files), {}, found.perhaps};
    if (style == ImportStyle::python && is_own_name(text.spec, text.importer)) {
        std::erase(out.files, text.importer);
        out.perhaps = out.perhaps && !out.files.empty();
    }
    if (out.files.empty() && by_path) {
        out.at = place_of(text, style).value_or("");
    }
    return out;
}

/// So is `till` where a file that is not indexed is beside the importer, but not `<till.h>`.
bool Leads::by_path(const ImportText& text, ImportStyle style) const {
    if (is_a_place(text)) {
        return true;
    }
    if ((style != ImportStyle::include && style != ImportStyle::path) || text.angled) {
        return false;
    }
    const auto path = joined(directory_of(text.importer), text.spec);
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
               !layouts_.before.has(path_before(layouts_.moves, file));
    });
    if (is.files.empty() && before != 0 && !due.at.empty()) {
        is.at = place_of(text, style).value_or("");
    }
    return is == due;
}

/// `config` that was found from the root is not the one that stands beside or above the file now:
/// Python looks in the directories that it is told of, and in no other because a module went there.
bool Leads::python_reads(const ImportText& text, const Lead& was, const Lead& is,
                         std::string& why) const {
    if (text.spec.starts_with('.')) {
        return true;
    }
    const auto from = python_roots(was.files, text.spec, text.taken);
    const auto to = python_roots(is.files, text.spec, text.taken);
    std::vector<std::string> due;
    std::ranges::transform(from, std::back_inserter(due),
                           [&](const auto& root) { return now(root); });
    std::ranges::sort(due);
    if (due == to) {
        return true;
    }
    if (from.size() != 1 || to.size() != 1) {
        return false;
    }
    // A package that goes whole is found from where it stands, as before: `backend/app` as `app`.
    if (!from[0].empty() && package_holder(layouts_.before, text.importer) == from[0] &&
        package_holder(layouts_.after, now(text.importer)) == to[0]) {
        return true;
    }
    if (from[0] == "src" && to[0].empty()) {
        if (directory_of(text.importer) != "src" || directory_of(now(text.importer)).empty()) {
            return true;
        }
        why = "it was found beside the file it is in, and `python " + std::string(text.importer) +
              "` looks in no directory above that";
    }
    if (from[0].empty() && to[0] == "src") {
        if (!searches_src_) {
            searches_src_ = searches_src(root_);
        }
        if (*searches_src_) {
            return true;
        }
        why = "it would be found in src/ if Python searches that, which no pyproject.toml, "
              "setup.cfg, setup.py, pytest.ini or tox.ini of the project says";
    }
    return false;
}

bool Leads::reads(const ImportText& text, const Lead& was, const Lead& is, ImportStyle style,
                  std::string& why) const {
    const auto spec = text.spec;
    const auto importer = text.importer;
    if (was.files == is.files && now(importer) == importer) {
        return true;
    }
    if (style == ImportStyle::python) {
        return python_reads(text, was, is, why);
    }
    if (was.files.size() != 1 || is.files.size() != 1) {
        return true;
    }
    if (style == ImportStyle::script) {
        const auto path = path_in(spec, style);
        return !script_names(path, was.files[0]) || script_names(path, is.files[0]);
    }
    return style != ImportStyle::include ||
           include_way(spec, text.angled, now(importer), is.files[0], layouts_.project_after) <=
               include_way(spec, text.angled, importer, was.files[0], layouts_.project);
}

std::string Leads::named_as_url(const ImportText& text, ImportStyle style, const Lead& was) const {
    if (!is_url(text.facts->language)) {
        return {};
    }
    const auto read = [&](std::string_view spec) {
        return url_path(style == ImportStyle::script ? unescaped(spec) : std::string(spec));
    };
    const auto path = path_in(text.spec, style);
    const auto said = read(path);
    if (said == path) {
        return {};
    }
    auto meant = text;
    meant.spec = said;
    const auto files = lead(layouts_.before, meant, style, false).files;
    // With `a b.js` and `a%20b.js` both there, Node takes the one and a bundler the other.
    const auto moves = [&](const std::string& file) { return now(file) != file; };
    if (files.size() != 1 || files == was.files ||
        !(moves(files[0]) || std::ranges::any_of(was.files, moves))) {
        return {};
    }
    if (was.at.empty()) {
        return files[0];
    }
    // With its directory it goes as a place does, whatever stands behind it: the path that it says
    // then, `lib/till.js` of `lib/till.js#desk`, is asked for from the root.
    const auto then = "./" + read(now(was.at));
    const auto root = std::string(name_of(text.importer));
    meant.importer = root;
    meant.spec = then;
    const bool goes =
        lead(layouts_.after, meant, style, false).files == std::vector<std::string>{now(files[0])};
    return goes ? std::string{} : files[0];
}

std::string Leads::through_link(const ImportText& text, ImportStyle style) const {
    if (links_.empty()) {
        return {};
    }
    std::vector<std::string> said; // the places of it, as far as they are known
    if (style != ImportStyle::python) {
        said.push_back(place_of(text, style).value_or(""));
        if (style != ImportStyle::script && !is_a_place(text)) {
            said.emplace_back(text.spec); // from the root
        }
    } else if (text.spec.starts_with('.')) {
        said.push_back(python_path(text.importer, text.spec).value_or(""));
    } else {
        said.push_back(python_path("", "." + std::string(text.spec)).value_or(""));
        said.push_back("src/" + said.front());
    }
    for (const auto& path : said) {
        const auto real = path.empty() ? std::nullopt : behind_link(links_, path);
        if (!real) {
            continue;
        }
        auto meant = text;
        const auto root = std::string(name_of(text.importer)); // it is said from there
        auto spec = (style == ImportStyle::script ? "./" : "") + *real;
        if (style == ImportStyle::python) {
            std::ranges::replace(spec, '/', '.');
        }
        meant.importer = root;
        meant.spec = spec;
        meant.angled = false;
        for (const auto& file : lead(layouts_.before, meant, style, false).files) {
            if (now(file) != file) {
                return file;
            }
        }
    }
    return {};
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
           std::ranges::find(taken, kHere) != taken.end();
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
        const auto cooked = style == ImportStyle::script && facts.language == "javascript"
                                ? cooked_script_path(text.spec)
                                : std::nullopt;
        const bool place = there != importer && by_path(text, style);
        auto was = lead(layouts_.before, text, style, place || is_a_place(text));
        if (cooked) {
            // Do not let a raw spelling and a cooked spelling select different workspace files.
            const auto raw = layouts_.before.named(text);
            const auto moves = [&](const auto& file) { return now(file) != file; };
            if ((was.perhaps || was.files.size() > 1 ||
                 (!raw.files.empty() && raw.files != was.files)) &&
                (there != importer || std::ranges::any_of(was.files, moves) ||
                 std::ranges::any_of(raw.files, moves))) {
                out.push_back(
                    {row, std::move(was), {}, "escaped import has ambiguous local targets"});
                continue;
            }
        }
        if (auto why = style == ImportStyle::script ? parted(was) : std::string{}; !why.empty()) {
            out.push_back({row, std::move(was), {}, std::move(why)});
            continue;
        }
        if (const auto file = named_as_url(text, style, was); !file.empty()) {
            out.push_back({row,
                           std::move(was),
                           {},
                           "it names " + file +
                               " by an escape or with a fragment or query, which are not "
                               "followed"});
            continue;
        }
        if (const auto file = was.files.empty() ? through_link(text, style) : std::string{};
            !file.empty()) {
            out.push_back(
                {row,
                 std::move(was),
                 {},
                 "it leads to " + file + " through a symbolic link, and nothing here follows one"});
            continue;
        }
        auto due = expected(was);
        auto then = text;
        then.importer = there;
        const auto is = lead(layouts_.after, then, style, !due.at.empty());
        std::string why;
        if (same(is, due, then, style) && reads(text, was, is, style, why)) {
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
        if (why.empty() && style == ImportStyle::include && was.files.size() == 1) {
            const auto other = outside_header(text.spec, text.angled, importer, was.files.front(),
                                              layouts_.project);
            why = other.empty() ? ""
                                : "a compiler finds " + other + " first, outside of the workspace";
        }
        auto what = Stale::What::broken;
        if (was.none() || (was.files.empty() && due.at == was.at && there == importer)) {
            // Written ahead of the move, it names the file by its new path. One word, or an
            // include in `<>`, may be a library's.
            if (there == importer && !text.angled &&
                text.spec.find_first_of("./") != std::string_view::npos) {
                what = Stale::What::ahead;
            }
            // `is` has some: with none it would be the same as `was`.
            why = "it names no file of the workspace, and would name " + is.files.front();
        }
        out.push_back({row, std::move(was), std::move(due), std::move(why), what});
    }
    return out;
}

} // namespace ulsp::edit::detail
