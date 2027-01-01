#include "analysis/resolve/rust_crates.hpp"

#include "cargo_crates.hpp"
#include "file_set.hpp"

namespace ulsp::analysis::resolve {

struct RustCrates::State {
    FileSet files;
    CargoCrates cargo{files};
    FlatMap<FileId, FileId> ours; // by the caller's
    std::vector<FileId> theirs;   // by ours

    std::vector<FileId> own(std::span<const FileId> those) const {
        std::vector<FileId> out;
        for (const auto file : those) {
            if (const auto found = ours.find(file); found != ours.end()) {
                out.push_back(found->second);
            }
        }
        return out;
    }

    std::vector<FileId> given(std::span<const FileId> those) const {
        std::vector<FileId> out;
        for (const auto file : those) {
            out.push_back(theirs[file]);
        }
        return out;
    }
};

RustCrates::RustCrates(std::span<const Source> sources, std::span<const Manifest> manifests)
    : state_(std::make_unique<State>()) {
    for (const auto& [file, path] : sources) {
        const auto id = state_->files.add(path);
        state_->ours[file] = id;
        state_->theirs.resize(id + 1);
        state_->theirs[id] = file;
    }
    for (const auto& [path, text] : manifests) {
        (void)state_->cargo.set(path, text); // one that does not read decides nothing
    }
    (void)state_->cargo.is_root(0); // links them: from here on nobody writes
}

RustCrates::~RustCrates() = default;

bool RustCrates::packaged(std::string_view path) const {
    return state_->cargo.packaged(path);
}

bool RustCrates::is_root(FileId file) const {
    const auto found = state_->ours.find(file);
    return found != state_->ours.end() && state_->cargo.is_root(found->second);
}

bool RustCrates::proc_macros(FileId file) const {
    const auto found = state_->ours.find(file);
    return found != state_->ours.end() && state_->cargo.proc_macros(found->second);
}

std::vector<FileId> RustCrates::roots_in(std::string_view dir) const {
    return state_->given(state_->cargo.roots_in(dir));
}

std::vector<FileId> RustCrates::sources_in(std::string_view dir) const {
    return state_->given(state_->files.in_dir(dir));
}

std::span<const FileId> RustCrates::sources() const {
    return state_->theirs;
}

bool RustCrates::paths_from_root(std::string_view path, std::span<const FileId> roots) const {
    return edition(path, roots) == CargoManifest::kFirstEdition;
}

std::uint16_t RustCrates::edition(std::string_view path, std::span<const FileId> roots) const {
    return state_->cargo.edition(path, state_->own(roots));
}

RustCrates::Named RustCrates::named(std::string_view path, std::span<const FileId> roots,
                                    std::string_view name) const {
    const auto crate = state_->cargo.named(path, state_->own(roots), name);
    return {.roots = state_->given(crate.roots),
            .known = crate.known && !crate.lost && crate.awaited.empty(),
            .doubt = crate.doubt};
}

} // namespace ulsp::analysis::resolve
