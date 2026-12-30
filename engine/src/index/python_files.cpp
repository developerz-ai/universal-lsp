#include "engine/index/python_files.hpp"

#include "analysis/extract/python_names.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::indexer {

using analysis::extract::Annotation;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::extract::runs_at;
using analysis::resolve::python_bound;
using analysis::resolve::python_read;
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

PythonBound PythonFiles::attribute(const PythonBound& of, std::string_view name,
                                   std::uint32_t place) {
    PythonBound out;
    out.unseen = of.unseen;
    out.valued = of.valued || of.given || !of.defs.empty() || of.folders != 0;
    for (const auto module : of.modules) {
        const auto its = python_read(*this, own_, module, name, place);
        out.defs.insert(out.defs.end(), its.defs.begin(), its.defs.end());
        out.modules.insert(out.modules.end(), its.modules.begin(), its.modules.end());
        out.unseen = out.unseen || its.unseen;
        out.valued = out.valued || its.valued || its.folders != 0;
    }
    return out;
}

std::optional<PythonBound> PythonFiles::read_early(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto receiver = facts_.str(refs.receiver[ref]);
    const auto name = facts_.str(refs.name[ref]);
    const auto first = receiver.empty() ? name : receiver.substr(0, receiver.find('.'));
    if (annotation(facts_, ref, path(own_)) != Annotation::either ||
        !analysis::resolve::differs(bindings(own_, first))) {
        return std::nullopt;
    }
    const auto place = runs_at(facts_, refs.range[ref].bytes.begin, refs.enclosing[ref]);
    if (place == kNone) {
        return std::nullopt;
    }
    auto early = python_bound(*this, std::span(&own_, 1), first, place);
    auto late = python_bound(*this, std::span(&own_, 1), first);
    const auto same = [&] {
        return early.defs == late.defs && early.modules == late.modules &&
               early.folders == late.folders && early.other() == late.other();
    };
    if (early.nothing() || same()) { // what is not there yet nobody reads there
        return std::nullopt;
    }
    const auto behind = receiver.empty()
                            ? std::string{}
                            : std::string(receiver.substr(first.size())) + "." + std::string(name);
    for (std::size_t dot = 0; dot < behind.size();) { // `.sub.Till` of `m.sub.Till`
        const auto next = std::min(behind.find('.', dot + 1), behind.size());
        const auto part = std::string_view(behind).substr(dot + 1, next - dot - 1);
        early = attribute(early, part, place);
        late = attribute(late, part, kNone);
        if (!early.other() && same()) {
            return std::nullopt;
        }
        dot = next;
    }
    return early;
}

std::uint32_t PythonFiles::read_at(std::optional<std::uint32_t> ref, std::uint32_t at,
                                   std::uint32_t enclosing) {
    const bool type = ref && (facts_.refs.context[*ref] == RefContext::type ||
                              annotation(facts_, *ref, path(own_)) == Annotation::late);
    return type ? kNone : runs_at(facts_, at, enclosing);
}

} // namespace ulsp::indexer
