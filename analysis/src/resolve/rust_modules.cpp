// The modules of a Rust crate as its declarations have them: which `mod` stands
// where, and which file it is. Where a path leads is rust_paths.cpp's.
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_paths.hpp"
#include "rust_shown.hpp"

#include <algorithm>
#include <span>

namespace ulsp::analysis::resolve {

using extract::DefKind;

std::string rust_joined(std::string_view inner, std::string_view name) {
    return inner.empty() ? std::string(name) : std::string(inner) + "::" + std::string(name);
}

void RustFound::add(const RustFound& other) {
    for (const auto ref : other.refs) {
        if (std::ranges::find(refs, ref) == refs.end()) {
            refs.push_back(ref);
        }
    }
    external = external || other.external;
    doubt = doubt || other.doubt;
    absent = absent || other.absent;
    open = open || other.open;
}

void RustFound::follow(const RustFound& start) {
    open = open || start.open;
    if (!refs.empty()) {
        doubt = doubt || start.doubt;
        // Of two modules of a name that a build picks one of, one may lack it.
        absent = absent || start.absent || start.refs.size() > 1;
    }
}

void RustTrace::add(const RustTrace& other) {
    names.insert(other.names.begin(), other.names.end());
    stems.insert(other.stems.begin(), other.stems.end());
}

RustPaths::RustPaths(Workspace& ws)
    : ws_(ws), layout_(
                   ws.files, ws.cargo,
                   [this](FileId root, std::span<const std::string> path) {
                       Passed refused;
                       return declares_file({root, {}}, path, refused);
                   },
                   [this](FileId file) { return elsewhere(file); }) {}

bool RustPaths::declares_file(const RustSpace& space, std::span<const std::string> path,
                              Passed& refused) {
    // No path left: an inline module of the name, the file is a stray one. And the first
    // module that does ends the walk: one asked before does not.
    if (path.empty() || !refused.emplace(space, path.size()).second) {
        return false;
    }
    const auto& record = ws_.records[space.file];
    const auto sid = ws_.strings.find(rust_joined(space.inner, path.front()));
    if (!sid) {
        return false;
    }
    // `#[cfg]` may keep `mod a {}` and `mod a;` both: the file is the module of the
    // build that declares it, whichever row comes first. A `#[path]` names another file
    // than the one that lies there (elsewhere()).
    bool inline_module = false;
    bool file_module = false;
    for (const auto row : record.rust_qualified.find(*sid)) {
        ++ws_.candidates_examined;
        if (record.surface().defs.kind[row] == DefKind::module) {
            const bool out = rust_out_of_line(record, row);
            file_module = file_module || (out && !record.rust_relocated(row));
            inline_module = inline_module || !out;
        }
    }
    if (inline_module && declares_file({space.file, rust_joined(space.inner, path.front())},
                                       path.subspan(1), refused)) {
        return true;
    }
    const auto file = file_module ? layout_.child(space, path.front()) : std::nullopt;
    if (!file) {
        return false;
    }
    const auto files = module_files(space, path.front());
    return std::ranges::find(files, *file) != files.end() &&
           (path.size() == 1 || declares_file({*file, {}}, path.subspan(1), refused));
}

std::vector<RustSpace> RustPaths::modules_at(const RustSpace& space,
                                             std::span<const std::string> path) {
    Passed passed;
    std::vector<RustSpace> out;
    modules_at(space, path, passed, out);
    return out;
}

void RustPaths::modules_at(const RustSpace& space, std::span<const std::string> path,
                           Passed& passed, std::vector<RustSpace>& out) {
    if (!passed.emplace(space, path.size()).second) {
        return;
    }
    if (path.empty()) {
        out.push_back(space);
        return;
    }
    const auto& record = ws_.records[space.file];
    const auto inner = rust_joined(space.inner, path.front());
    const auto sid = ws_.strings.find(inner);
    bool inline_module = false;
    bool file_module = false;
    for (const auto row :
         sid ? record.rust_qualified.find(*sid) : std::span<const std::uint32_t>{}) {
        ++ws_.candidates_examined;
        if (record.surface().defs.kind[row] == DefKind::module) {
            (rust_out_of_line(record, row) ? file_module : inline_module) = true;
        }
    }
    if (inline_module) {
        modules_at({space.file, inner}, path.subspan(1), passed, out);
    }
    for (const auto file :
         file_module ? module_files(space, path.front()) : std::vector<FileId>{}) {
        modules_at({file, {}}, path.subspan(1), passed, out);
    }
}

std::string rust_uses_of(std::string_view path) {
    return "use " + std::string(path);
}

std::string rust_crates_of(std::string_view path) {
    return "extern crate " + std::string(path);
}

void RustPaths::clear() {
    layout_.clear();
    elsewhere_.reset();
    uses_.clear();
    answers_.clear();
    hands_.clear();
    item_calls_.clear();
    writers_.clear();
    unseen_.clear();
}

const RustPaths::ItemCalls& RustPaths::item_calls(const RustSpace& in) {
    static const ItemCalls none;
    const auto [known, first] = item_calls_.try_emplace(in.file);
    auto& modules = known->second;
    if (first) {
        const auto& record = ws_.records[in.file];
        const auto& facts = record.surface();
        const auto around = [&](std::uint32_t at) -> ItemCalls& {
            auto module = extract::definition_at(facts, at);
            while (module != extract::kNone && facts.defs.kind[module] != DefKind::module) {
                module = facts.defs.parent[module];
            }
            return modules[module == extract::kNone
                               ? std::string{}
                               : std::string(facts.str(facts.defs.qualified_name[module]))];
        };
        for (std::size_t call = 0; call < record.rust_item_calls.size(); ++call) {
            ++ws_.candidates_examined;
            around(record.rust_item_calls[call].at).written.push_back(call);
        }
        for (std::uint32_t call = 0; call < facts.given->size(); ++call) {
            ++ws_.candidates_examined;
            around(facts.given->text[call].begin - 1).given.push_back(call);
        }
        // Query::writes_items() stops at the first that answers. Which one that is says what an
        // answer read: not the order of the text, which is told to nobody (rust_shown).
        if (facts.given->size() > 1) {
            const RustGivenTo each(facts, RustMacrosAbove(facts));
            for (auto& [_, calls] : modules) {
                std::ranges::sort(calls.given, {}, [&](std::uint32_t c) { return each.call(c); });
            }
        }
    }
    const auto calls = modules.find(in.inner);
    return calls == modules.end() ? none : calls->second;
}

const RustUses& RustPaths::uses(FileId file) {
    auto& held = uses_[file];
    if (held == nullptr) {
        held = std::make_shared<const RustUses>(ws_.strings, ws_.records[file].surface());
        ws_.candidates_examined += held->all.size();
    }
    return *held;
}

bool RustPaths::sees_private(const RustSpace& from, SymRef item, bool internal) {
    if (internal) {
        return layout_.same_crate(from.file, item.file) != RustSees::no;
    }
    const auto& defs = ws_.records[item.file].surface().defs;
    auto module = item.def;
    while (module != extract::kNone && defs.kind[module] != DefKind::module) {
        module = defs.parent[module];
    }
    const auto& facts = ws_.records[item.file].surface();
    return layout_.inside(from,
                          {item.file, module == extract::kNone
                                          ? std::string{}
                                          : std::string(facts.str(defs.qualified_name[module]))}) !=
           RustSees::no;
}

bool RustPaths::undeclared(const RustSpace& in, std::string_view name) {
    return layout_.child(in, name) && !declares(in, name);
}

std::optional<std::uint32_t> RustPaths::module_row(const RustSpace& in,
                                                   std::string_view name) const {
    const auto& record = ws_.records[in.file];
    const auto sid = ws_.strings.find(rust_joined(in.inner, name));
    if (!sid) {
        return std::nullopt;
    }
    for (const auto row : record.rust_qualified.find(*sid)) {
        ++ws_.candidates_examined;
        if (record.surface().defs.kind[row] == DefKind::module) {
            return row;
        }
    }
    return std::nullopt;
}

bool RustPaths::declares(const RustSpace& in, std::string_view name) const {
    return module_row(in, name).has_value();
}

} // namespace ulsp::analysis::resolve
