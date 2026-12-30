#include "engine/index/python_files.hpp"

#include "analysis/extract/python_names.hpp"
#include "engine/index/reference_sites.hpp"

#include <span>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::resolve::python_bound;
using analysis::resolve::PythonBound;

namespace {

/// `from __future__ import annotations`, of which the facts have nothing. It stands above all other
/// code, so at the start of a line.
bool reads_annotations_late(std::string_view text) {
    constexpr std::string_view statement = "from __future__ import ";
    for (auto at = text.find(statement); at != std::string_view::npos;
         at = text.find(statement, at + 1)) {
        const auto names = text.substr(at + statement.size());
        const auto end = names.find(names.starts_with('(') ? ')' : '\n');
        if ((at == 0 || text[at - 1] == '\n') &&
            names.substr(0, end).find("annotations") != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

const FileFacts* PythonFiles::facts(std::uint32_t file) {
    if (file == own_) {
        return &facts_;
    }
    const auto& extracted = snap_.files()[file]->extracted;
    if (extracted == nullptr) { // a config file
        return nullptr;
    }
    const FileFacts& said = extracted->surface();
    return said.language == "python" ? &said : nullptr;
}

std::string_view PythonFiles::path(std::uint32_t file) {
    return snap_.files()[file]->path;
}

std::optional<std::uint32_t> PythonFiles::at(std::string_view path) {
    return snap_.file_index(path);
}

std::optional<PythonBound> PythonFiles::read_early(std::string_view text, std::uint32_t ref) {
    const auto& refs = facts_.refs;
    if (refs.context[ref] != RefContext::type || refs.receiver[ref].length != 0) {
        return std::nullopt;
    }
    const auto name = facts_.str(refs.name[ref]);
    const auto begin = identifier_in(text, refs.range[ref].bytes, name).begin;
    const auto place = analysis::extract::runs_at(facts_, begin, refs.enclosing[ref]);
    const bool quoted = begin != 0 && (text[begin - 1] == '"' || text[begin - 1] == '\'');
    if (place == kNone || quoted || !analysis::resolve::differs(bindings(own_, name)) ||
        path(own_).ends_with(".pyi") || reads_annotations_late(text)) {
        return std::nullopt;
    }
    auto early = python_bound(*this, std::span(&own_, 1), name, place);
    const auto late = python_bound(*this, std::span(&own_, 1), name);
    const bool one =
        early.nothing() || // what is not there yet nobody reads there
        (early.defs == late.defs && early.modules == late.modules && early.other() == late.other());
    return one ? std::nullopt : std::optional(std::move(early));
}

} // namespace ulsp::indexer
