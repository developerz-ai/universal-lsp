// Files of Rust and the manifests beside them, as RustLinks asks for them: their facts and nothing
// else of an index.
#ifndef ULSP_TESTS_ANALYSIS_RUST_FILES_HPP
#define ULSP_TESTS_ANALYSIS_RUST_FILES_HPP

#include "analysis/resolve/rust_taken.hpp"
#include "support.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::test {

using Sources = std::map<std::string, std::string>;

/// Not `inline`: each file has its own, made before what the file makes of it. The one of a program
/// is made when any of its files is, on Windows after the constants of another.
const std::string kEdition2021 =
    "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n";

class Given final : public resolve::RustFiles {
public:
    explicit Given(const Sources& files) {
        std::vector<resolve::RustCrates::Source> sources;
        std::vector<resolve::RustCrates::Manifest> manifests;
        for (const auto& [path, text] : files) {
            const auto file = static_cast<resolve::FileId>(paths_.size());
            paths_.push_back(path);
            files_.emplace(path, file);
            const bool rust = path.ends_with(".rs");
            facts_.push_back(test::extract("rust", rust ? text : ""));
            if (rust) {
                sources.push_back({file, path});
            } else {
                manifests.push_back({path, text});
            }
        }
        crates_ = std::make_unique<resolve::RustCrates>(sources, manifests);
    }

    const extract::FileFacts* facts(resolve::FileId file) override {
        return paths_[file].ends_with(".rs") ? &facts_[file] : nullptr;
    }

    std::string_view path(resolve::FileId file) override { return paths_[file]; }

    std::optional<resolve::FileId> file(std::string_view path) override {
        const auto found = files_.find(path); // the steps of a walk are counted, and these with it
        return found == files_.end() ? std::nullopt : std::optional(found->second);
    }

    const resolve::RustCrates& crates() override { return *crates_; }

    std::vector<resolve::SymRef> macros(std::string_view name) override {
        std::vector<resolve::SymRef> out;
        for (std::uint32_t file = 0; file < facts_.size(); ++file) {
            const auto& f = facts_[file];
            for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
                if (f.defs.kind[d] == extract::DefKind::macro && f.str(f.defs.name[d]) == name) {
                    out.push_back({file, d});
                }
            }
        }
        return out;
    }

    /// `src/a.rs:T`, one after the other: what those are.
    std::string said(const std::vector<resolve::SymRef>& defs) const {
        std::string out;
        for (const auto& ref : defs) {
            const auto& f = facts_[ref.file];
            out += (out.empty() ? "" : " ") + paths_[ref.file] + ":" +
                   (ref.def == extract::kNone ? "*"
                                              : std::string(f.str(f.defs.qualified_name[ref.def])));
        }
        return out;
    }

    std::string said(const resolve::RustTaken& taken) const {
        return said(taken.defs) + (taken.outside ? " outside" : "") +
               (taken.untold ? " untold" : "");
    }

private:
    std::vector<std::string> paths_;
    std::map<std::string, resolve::FileId, std::less<>> files_;
    std::vector<extract::FileFacts> facts_;
    std::unique_ptr<resolve::RustCrates> crates_;
};

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RUST_FILES_HPP
