#include "index/named_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/js_modules.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "engine/index/queries.hpp"
#include "index/index_layout.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>

namespace ulsp::indexer {
namespace {

using analysis::extract::name_byte;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;

/// What the resolver reads as an ECMAScript module: no other language has js_module()'s rules.
bool is_script(std::string_view language) {
    return language == "typescript" || language == "tsx" || language == "javascript";
}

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

/// How many words both end in: 2 for `crate::b::shop` and `src/b/shop`.
std::size_t alike(std::string_view spec, std::string_view called) {
    std::size_t words = 0;
    for (auto word = take_word(spec); !word.empty() && word == take_word(called);
         word = take_word(spec)) {
        ++words;
    }
    return words;
}

} // namespace

bool spec_names(std::string_view spec, std::string_view path) {
    return std::ranges::any_of(calls_of(path), [&](std::string_view called) {
        const auto name = called.substr(called.rfind('/') + 1);
        auto said = spec;
        if (const auto dot = said.rfind('.');
            dot != std::string_view::npos && dot != 0 && said.substr(0, dot).ends_with(name)) {
            said = said.substr(0, dot); // `./load.js`
        }
        return !name.empty() && said.ends_with(name) &&
               (said.size() == name.size() || !name_byte(said[said.size() - name.size() - 1]));
    });
}

bool NamedFiles::unseen(std::string_view spec) {
    const auto language = snap_.files()[importer_]->language();
    if ((!is_script(language) && language != "python") || !of(spec).empty()) {
        return false;
    }
    const auto& t = snap_.symbols();
    return std::ranges::none_of(snap_.exact(spec), [&](analysis::index::Row row) {
        return t.kind[row] == NodeKind::module && t.name(row) == spec;
    });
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

std::vector<std::uint32_t> NamedFiles::of(std::string_view spec,
                                          std::span<const std::string_view> members) {
    const auto& importer = *snap_.files()[importer_];
    const auto lookup = [this](std::string_view path) { return source(path); };
    if (is_script(importer.language())) {
        const auto* project =
            spec.starts_with('.') ? nullptr : &snap_.layout().project(snap_.files(), root_);
        const auto file = analysis::resolve::js_module(importer.path, spec, lookup, project).file;
        return file ? std::vector{*file} : std::vector<std::uint32_t>{};
    }
    if (importer.language() == "python") {
        return analysis::resolve::python_modules(importer.path, spec, members, lookup);
    }
    std::vector<std::uint32_t> out;
    add_called(spec, out);
    for (const auto member : members) {
        add_called(std::string(spec) + "." + std::string(member), out);
    }
    return out;
}

void NamedFiles::add_called(std::string_view spec, std::vector<std::uint32_t>& out) {
    if (!called_) {
        called_.emplace();
        for (const auto file : all()) {
            for (auto called : calls_of(snap_.files()[file]->path)) {
                if (const auto word = take_word(called); !word.empty()) {
                    (*called_)[word].push_back(file);
                }
            }
        }
    }
    std::vector<std::uint32_t> best;
    std::size_t most = 0;
    const auto look = [&](std::string_view said) {
        auto rest = said;
        const auto found = called_->find(take_word(rest));
        if (found == called_->end()) {
            return;
        }
        for (const auto file : found->second) {
            const std::string_view path = snap_.files()[file]->path;
            if (!spec_names(spec, path)) {
                continue;
            }
            const auto calls = calls_of(path);
            const auto words = std::max(alike(said, calls[0]), alike(said, calls[1]));
            if (words > most) {
                best.clear();
                most = words;
            }
            if (words == most) {
                best.push_back(file);
            }
        }
    };
    look(spec);
    auto before = spec; // `./load` of `./load.js`
    take_word(before);
    look(before);
    std::ranges::copy_if(best, std::back_inserter(out), [&](std::uint32_t file) {
        return std::ranges::find(out, file) == out.end();
    });
}

} // namespace ulsp::indexer
