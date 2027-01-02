#include "index/named_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/js_modules.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "engine/index/queries.hpp"
#include "index/index_layout.hpp"
#include "index/type_scopes.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>

namespace ulsp::indexer {
namespace {

using analysis::extract::name_byte;
using analysis::graph::EdgeKind;

/// What an import may call the file at `path`: `a/load`, and `a` for `a/index`, else "".
std::array<std::string_view, 2> calls_of(std::string_view path) {
    const auto stem = path.substr(0, path.rfind('.'));
    for (const std::string_view index : {"/index", "/__init__", "/mod", "/init"}) {
        if (stem.ends_with(index)) {
            return {stem, stem.substr(0, stem.size() - index.size())};
        }
    }
    return {stem, {}};
}

/// Takes the last word off `text`.
std::string_view take_word(std::string_view& text) {
    while (!text.empty() && !name_byte(text.back())) {
        text.remove_suffix(1);
    }
    const auto whole = text;
    while (!text.empty() && name_byte(text.back())) {
        text.remove_suffix(1);
    }
    return whole.substr(text.size());
}

std::size_t words_in(std::string_view text) {
    std::size_t words = 0;
    while (!take_word(text).empty()) {
        ++words;
    }
    return words;
}

/// How many words both end in: 2 for `crate::b::shop` and `src/b/shop`.
std::size_t alike(std::string_view spec, std::string_view called) {
    std::size_t words = 0;
    for (auto word = take_word(spec); !word.empty() && word == take_word(called);
         word = take_word(spec)) {
        ++words;
    }
    return words;
}

/// How many words of its path a file has to have in common with `spec`: all that a path of Rust's
/// says from this crate or module on, `crate::gen::till` and `gen::till` of `mod gen;`.
std::size_t due(const analysis::extract::FileFacts& facts, std::string_view spec) {
    if (facts.language != "rust") {
        return 0;
    }
    auto rest = spec;
    for (const std::string_view from : {"crate::", "self::", "super::"}) {
        while (rest.starts_with(from)) {
            rest.remove_prefix(from.size());
        }
    }
    const auto first = rest.substr(0, rest.find("::"));
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; rest.size() == spec.size() && d < defs.size(); ++d) {
        if (defs.kind[d] == analysis::extract::DefKind::module &&
            facts.str(defs.name[d]) == first) {
            return words_in(rest);
        }
    }
    return rest.size() == spec.size() ? 0 : words_in(rest); // else of another crate
}

} // namespace

bool is_script(std::string_view language) noexcept {
    return language == "typescript" || language == "tsx" || language == "javascript";
}

bool spec_names(std::string_view spec, std::string_view path) {
    CalledFiles one;
    one.add(path);
    return one.named_by(spec);
}

void CalledFiles::add(std::string_view path) {
    ++files_;
    for (const auto called : calls_of(path)) {
        if (const auto name = called.substr(called.rfind('/') + 1); !name.empty()) {
            names_.emplace(name);
        }
    }
}

bool CalledFiles::named_by(std::string_view spec) const {
    const auto ends_in_one = [&](std::string_view said) { // no name has a slash
        for (auto at = said.rfind('/') + 1; at < said.size(); ++at) {
            if ((at == 0 || !name_byte(said[at - 1])) && names_.contains(said.substr(at))) {
                return true;
            }
        }
        return false;
    };
    const auto dot = spec.rfind('.');
    return ends_in_one(spec) || // `myapp.app`, and `./load.js`
           (dot != std::string_view::npos && dot != 0 && ends_in_one(spec.substr(0, dot)));
}

const std::vector<std::uint32_t>& NamedFiles::all() {
    if (!all_) { // among the edges of a file are those to all that it defines
        all_.emplace();
        for (const QueryEdge& e : snap_.graph().out(snap_.file_node(importer_))) {
            const NodeRef& to = snap_.graph().ref(e.node);
            if (e.kind == EdgeKind::imports && to.row == kNoIndex) {
                all_->push_back(to.file);
            }
        }
    }
    return *all_;
}

std::optional<std::uint32_t> NamedFiles::source(std::string_view path) const {
    const auto file = snap_.file_index(path);
    return file && !snap_.files()[*file]->is_config() ? file : std::nullopt;
}

std::optional<std::vector<std::uint32_t>>
NamedFiles::before(std::string_view spec, std::span<const std::string_view> members,
                   std::string_view gone) {
    const auto& importer = *snap_.files()[importer_];
    const auto lookup = [&](std::string_view path) {
        const auto file = source(path);
        return !file && !gone.empty() && path == gone ? std::optional(kNoIndex) : file;
    };
    if (is_script(importer.language())) {
        const auto* project =
            spec.starts_with('.') ? nullptr : &snap_.layout().project(snap_.files(), root_);
        const auto file = analysis::resolve::js_module(importer.path, spec, lookup, project).file;
        return file ? std::vector{*file} : std::vector<std::uint32_t>{};
    }
    if (importer.language() == "python") {
        return analysis::resolve::python_lead(importer.path, importer.extracted->surface(), spec,
                                              members, lookup)
            .files();
    }
    return std::nullopt;
}

std::vector<std::uint32_t> NamedFiles::of(std::string_view spec,
                                          std::span<const std::string_view> members) {
    if (auto ruled = before(spec, members, {})) {
        return *std::move(ruled);
    }
    auto out = called_like(spec);
    for (const auto member : members) {
        add_called(std::string(spec) + "." + std::string(member), out);
    }
    return out;
}

std::set<std::string_view> NamedFiles::packages(std::string_view spec) {
    std::set<std::string_view> imported;
    for (const auto file : all()) {
        imported.insert(directory_of(snap_.files()[file]->path));
    }
    const auto& facts = snap_.files()[importer_]->extracted->surface();
    std::size_t most = 1;
    std::set<std::string_view> out;
    for (const auto directory : imported) {
        const auto words = alike(spec, directory);
        const bool others = std::ranges::any_of(facts.imports.spec, [&](const auto& each) {
            const auto said = facts.str(each);
            return said != spec && alike(said, directory) >= words;
        });
        if (words < most || others) {
            continue;
        }
        if (words > most) {
            out.clear();
            most = words;
        }
        out.insert(directory);
    }
    return out;
}

std::vector<std::uint32_t> NamedFiles::called_like(std::string_view spec) {
    std::vector<std::uint32_t> out;
    add_called(spec, out);
    return out;
}

std::vector<std::pair<std::uint32_t, std::size_t>> NamedFiles::called(std::string_view spec) const {
    std::vector<std::pair<std::uint32_t, std::size_t>> out;
    const auto look = [&](std::string_view said) {
        auto rest = said;
        const auto found = by_word_.find(take_word(rest));
        if (found == by_word_.end()) {
            return;
        }
        for (const auto file : found->second) {
            const std::string_view path = snap_.files()[file]->path;
            if (spec_names(spec, path)) {
                const auto calls = calls_of(path);
                out.emplace_back(file, std::max(alike(said, calls[0]), alike(said, calls[1])));
            }
        }
    };
    look(spec);
    auto before = spec; // `./load` of `./load.js`
    take_word(before);
    look(before);
    return out;
}

void NamedFiles::add_called(std::string_view spec, std::vector<std::uint32_t>& out) {
    if (!said_) {
        said_.emplace();
        for (const auto file : all()) {
            for (auto called : calls_of(snap_.files()[file]->path)) {
                if (const auto word = take_word(called); !word.empty()) {
                    by_word_[word].push_back(file);
                }
            }
        }
        const auto& facts = snap_.files()[importer_]->extracted->surface();
        const auto say = [&](std::string_view said) {
            for (const auto& [file, words] : called(said)) {
                auto& most = (*said_)[file];
                most = std::max(most, words);
            }
        };
        for (const auto each : facts.imports.spec) {
            const auto said = facts.str(each);
            say(said);
            if (const auto item = said.rfind("::"); item != std::string_view::npos) {
                say(said.substr(0, item)); // `use crate::till::open`
            }
        }
    }
    const auto wanted = due(snap_.files()[importer_]->extracted->surface(), spec);
    std::size_t most = 0;
    std::vector<std::uint32_t> best;
    for (const auto& [file, words] : called(spec)) {
        const auto rival = said_->find(file);
        if (words < wanted || words < most || (rival != said_->end() && words < rival->second)) {
            continue;
        }
        if (words > most) {
            best.clear();
            most = words;
        }
        best.push_back(file);
    }
    std::ranges::copy_if(best, std::back_inserter(out), [&](std::uint32_t file) {
        return std::ranges::find(out, file) == out.end();
    });
}

} // namespace ulsp::indexer
