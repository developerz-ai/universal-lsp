// The modules of a Rust crate as its declarations have them: which `mod` stands
// where, and which file it is. Where a path leads is rust_paths.cpp's.
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_paths.hpp"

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
}

void RustTrace::add(const RustTrace& other) {
    names.insert(other.names.begin(), other.names.end());
    stems.insert(other.stems.begin(), other.stems.end());
}

RustPaths::RustPaths(Workspace& ws)
    : ws_(ws), layout_(ws.files, [this](FileId root, std::span<const std::string> path) {
          return declares_file({root, {}}, path);
      }) {}

bool RustPaths::declares_file(const RustSpace& space, std::span<const std::string> path) {
    if (path.empty()) {
        return false; // an inline module of the name: the file is a stray one
    }
    const auto& record = ws_.records[space.file];
    const auto sid = ws_.strings.find(rust_joined(space.inner, path.front()));
    if (!sid) {
        return false;
    }
    // `#[cfg]` may keep `mod a {}` and `mod a;` both: the file is the module of the
    // build that declares it, whichever row comes first.
    bool inline_module = false;
    bool file_module = false;
    for (const auto row : record.rust_qualified.find(*sid)) {
        ++ws_.candidates_examined;
        if (record.surface().defs.kind[row] == DefKind::module) {
            (rust_out_of_line(record, row) ? file_module : inline_module) = true;
        }
    }
    if (file_module && path.size() == 1 && module_file(space, path.front())) {
        return true; // `mod lib;`: the file is that module, unless a `#[path]` moves it
    }
    if (inline_module &&
        declares_file({space.file, rust_joined(space.inner, path.front())}, path.subspan(1))) {
        return true;
    }
    const auto file = file_module ? module_file(space, path.front()) : std::nullopt;
    return file && declares_file({*file, {}}, path.subspan(1));
}

std::vector<RustSpace> RustPaths::modules_at(const RustSpace& space,
                                             std::span<const std::string> path) {
    if (path.empty()) {
        return {space};
    }
    const auto& record = ws_.records[space.file];
    const auto inner = rust_joined(space.inner, path.front());
    const auto sid = ws_.strings.find(inner);
    std::vector<RustSpace> out;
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
        out = modules_at({space.file, inner}, path.subspan(1));
    }
    if (const auto file = file_module ? module_file(space, path.front()) : std::nullopt) {
        for (auto& module : modules_at({*file, {}}, path.subspan(1))) {
            out.push_back(std::move(module));
        }
    }
    return out;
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

std::optional<FileId> RustPaths::module_file(const RustSpace& in, std::string_view name) {
    const auto& record = ws_.records[in.file];
    // `#[path = "a.rs"]` is read from the directory of a mod-rs file, or of the
    // inline module around it: there it names the layout's file.
    const auto path = ws_.files.path(in.file);
    const bool mod_rs = layout_.is_root(in.file) || paths::basename(path) == "mod.rs";
    // Every declaration of `module` takes its file elsewhere: one that does not
    // (another `#[cfg]`'s) keeps the layout's file an answer.
    const auto relocated = [&](std::string_view module) {
        const auto sid = ws_.strings.find(module);
        bool moved = false;
        for (const auto row :
             sid ? record.rust_qualified.find(*sid) : std::span<const std::uint32_t>{}) {
            ++ws_.candidates_examined;
            if (record.surface().defs.kind[row] != DefKind::module) {
                continue;
            }
            const bool here =
                record.rust_beside(row) && (mod_rs || module.find("::") != std::string_view::npos);
            if (record.rust_relocated(row) && !here) {
                moved = true;
            } else if (rust_out_of_line(record, row)) {
                return false;
            }
        }
        return moved;
    };
    const auto own = rust_joined(in.inner, name);
    for (auto cut = own.find("::"); cut != std::string::npos; cut = own.find("::", cut + 2)) {
        if (relocated(std::string_view(own).substr(0, cut))) {
            return std::nullopt;
        }
    }
    return relocated(own) ? std::nullopt : layout_.child(in, name);
}

bool RustPaths::declares(const RustSpace& in, std::string_view name) const {
    return module_row(in, name).has_value();
}

} // namespace ulsp::analysis::resolve
