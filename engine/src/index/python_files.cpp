#include "engine/index/python_files.hpp"

#include "analysis/extract/python_names.hpp"

#include <span>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::Annotation;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::extract::runs_at;
using analysis::resolve::python_bound;
using analysis::resolve::PythonBound;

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

std::optional<PythonBound> PythonFiles::read_early(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto name = facts_.str(refs.name[ref]);
    if (annotation(facts_, ref, path(own_)) != Annotation::either ||
        refs.receiver[ref].length != 0 || !analysis::resolve::differs(bindings(own_, name))) {
        return std::nullopt;
    }
    const auto place = runs_at(facts_, refs.range[ref].bytes.begin, refs.enclosing[ref]);
    if (place == kNone) {
        return std::nullopt;
    }
    auto early = python_bound(*this, std::span(&own_, 1), name, place);
    const auto late = python_bound(*this, std::span(&own_, 1), name);
    const bool one =
        early.nothing() || // what is not there yet nobody reads there
        (early.defs == late.defs && early.modules == late.modules && early.other() == late.other());
    return one ? std::nullopt : std::optional(std::move(early));
}

std::uint32_t PythonFiles::read_at(std::optional<std::uint32_t> ref, std::uint32_t at,
                                   std::uint32_t enclosing) {
    const bool type = ref && (facts_.refs.context[*ref] == RefContext::type ||
                              annotation(facts_, *ref, path(own_)) == Annotation::late);
    return type ? kNone : runs_at(facts_, at, enclosing);
}

} // namespace ulsp::indexer
