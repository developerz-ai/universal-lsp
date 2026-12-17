// The modules of a Rust crate as its declarations have them: which `mod` stands
// where, and which file it is. Where a path leads is rust_paths.cpp's.
#include "lookup.hpp"
#include "records.hpp"
#include "rust_paths.hpp"

#include <algorithm>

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
}

void RustTrace::add(const RustTrace& other) {
    names.insert(other.names.begin(), other.names.end());
    stems.insert(other.stems.begin(), other.stems.end());
}

RustPaths::RustPaths(Workspace& ws)
    : ws_(ws), layout_(ws.files, [this](FileId root, std::span<const std::string> path) {
          return declares_file(root, path);
      }) {}

bool RustPaths::declares_file(FileId root, std::span<const std::string> path) {
    RustSpace space{root, {}};
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto row = module_row(space, path[i]);
        if (!row) {
            return false;
        }
        if (!rust_out_of_line(ws_.records[space.file], *row)) {
            space.inner = rust_joined(space.inner, path[i]);
            continue;
        }
        if (i + 1 == path.size()) {
            return true; // `mod lib;`: the file is that module
        }
        const auto file = layout_.child(space, path[i]);
        if (!file) {
            return false;
        }
        space = {*file, {}};
    }
    return false; // an inline module of the name: the file is a stray one
}

std::string rust_uses_of(std::string_view path) {
    return "use " + std::string(path);
}

void RustPaths::clear() {
    layout_.clear();
    uses_.clear();
    answers_.clear();
}

const RustUses& RustPaths::uses(FileId file) {
    auto& held = uses_[file];
    if (held == nullptr) {
        held = std::make_shared<const RustUses>(ws_.strings, ws_.records[file].surface());
        ws_.candidates_examined += held->all.size();
    }
    return *held;
}

bool RustPaths::undeclared(const RustSpace& in, std::string_view name) {
    return layout_.child(in, name) && !declares(in, name);
}

std::optional<std::uint32_t> RustPaths::module_row(const RustSpace& in,
                                                   std::string_view name) const {
    const auto& record = ws_.records[in.file];
    const auto& facts = record.surface();
    const auto sid = ws_.strings.find(name);
    if (!sid) {
        return std::nullopt;
    }
    const auto whole = rust_joined(in.inner, name);
    for (const auto row : record.by_name.find(*sid)) {
        if (facts.defs.kind[row] == DefKind::module &&
            facts.str(facts.defs.qualified_name[row]) == whole) {
            return row;
        }
    }
    return std::nullopt;
}

bool RustPaths::declares(const RustSpace& in, std::string_view name) const {
    return module_row(in, name).has_value();
}

} // namespace ulsp::analysis::resolve
