// RESOLVE section after RESOLVE section: a checkpoint copies what an earlier one wrote of a
// file that was not resolved again, whatever files came and went around it, and what nobody
// names any more does not pile up.
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "resolutions.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;
using analysis::resolve::FileId;
using analysis::resolve::FileResolution;
using analysis::resolve::kNoFile;

std::shared_ptr<const cache::StoredResolutions> opened(const std::string& section) {
    const auto bytes = std::make_shared<const std::string>(section);
    return std::make_shared<const cache::StoredResolutions>(*bytes, bytes);
}

/// Files by name, each with a resolution that tells of others by name: a section's numbers
/// are another matter.
class Project {
public:
    explicit Project(std::uint32_t seed) : random_(seed) {
        for (int i = 0; i < 12; ++i) {
            files_.emplace(name(below(400)), File{});
        }
        for (auto& [path, file] : files_) {
            file = resolved();
        }
    }

    /// Changes, adds or removes some files; whoever had an edge to one that went is resolved
    /// again. `changed`: those that were.
    std::set<std::string> edit(bool moves) {
        std::set<std::string> changed;
        for (std::uint32_t n = 0; n < 1 + below(3); ++n) {
            const auto what = moves ? below(3) : 0;
            if (what == 1) {
                changed.insert(files_.emplace(name(below(400)), File{}).first->first);
            } else if (what == 2 && files_.size() > 4) {
                const std::string gone = any();
                files_.erase(gone);
                changed.erase(gone);
                for (const auto& [path, file] : files_) {
                    if (file.uses.contains(gone)) {
                        changed.insert(path);
                    }
                }
            } else {
                changed.insert(any());
            }
        }
        for (const auto& path : changed) {
            files_.at(path) = resolved();
        }
        return changed;
    }

    /// Every file's resolution, in path order, as a section has them.
    std::vector<FileResolution> all() const {
        std::vector<FileResolution> out;
        for (const auto& [path, file] : files_) {
            auto r = file.resolution;
            for (auto& edge : r.edges) {
                edge.to.file = ordinal(file.named.at(edge.to.file));
            }
            std::ranges::sort(r.edges, {}, [](const auto& e) {
                return std::tuple{e.from_def, e.to.file,    e.to.def,
                                  e.kind,     e.provenance, e.candidates};
            });
            for (auto& import : r.imports) {
                for (auto& target : import.targets) {
                    target = ordinal(file.named.at(target));
                }
            }
            out.push_back(std::move(r));
        }
        return out;
    }

    std::vector<std::string> paths() const {
        std::vector<std::string> out;
        for (const auto& [path, file] : files_) {
            out.push_back(path);
        }
        return out;
    }

private:
    struct File {
        FileResolution resolution; // file ids: places in `named`
        std::vector<std::string> named;
        std::set<std::string> uses;
    };

    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(random_() % n); }

    static std::string name(std::uint32_t n) { return "f" + std::to_string(1000 + n) + ".ts"; }

    const std::string& any() {
        return std::next(files_.begin(), below(static_cast<std::uint32_t>(files_.size())))->first;
    }

    FileId ordinal(const std::string& path) const {
        return static_cast<FileId>(std::distance(files_.begin(), files_.find(path)));
    }

    File resolved() {
        File file;
        const auto to = [&] {
            file.named.push_back(any());
            file.uses.insert(file.named.back());
            return static_cast<FileId>(file.named.size() - 1);
        };
        auto& r = file.resolution;
        for (std::uint32_t i = 0; i < below(3); ++i) {
            r.imports.push_back({.targets = {to()},
                                 .external = below(2) == 0,
                                 .wildcard = below(2) == 0,
                                 .original = "Original" + std::to_string(below(40)),
                                 .implicit_binding = below(2) == 0 ? "" : "bound"});
        }
        for (std::uint32_t from = 0; from < below(6); ++from) {
            r.edges.push_back({from, {to(), below(300)}, EdgeKind::calls, Provenance::resolved});
        }
        for (std::uint32_t from = 0; from < below(4); ++from) {
            const auto file_of_all = to(); // the same few candidates again and again
            for (std::uint32_t def = 0; def < 3; ++def) {
                r.edges.push_back({from,
                                   {file_of_all, def},
                                   EdgeKind::calls_candidate,
                                   Provenance::heuristic,
                                   3});
            }
        }
        std::set<std::string> names;
        for (std::uint32_t n = 0; n < below(8); ++n) {
            names.insert("name" + std::to_string(below(500)));
        }
        r.consulted.assign(names.begin(), names.end());
        r.import_stems = {"stem" + std::to_string(below(20)), "stem" + std::to_string(below(20))};
        r.parked = below(4);
        r.over_cap = below(4);
        r.external = below(400);
        return file;
    }

    std::mt19937 random_; // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    std::map<std::string, File> files_;
};

/// The section of `project` after `stored`, which has `before`'s files: those of `changed`
/// encoded, the others kept.
std::string after(const std::shared_ptr<const cache::StoredResolutions>& stored,
                  const std::vector<std::string>& before, const Project& project,
                  const std::set<std::string>& changed) {
    const auto now = project.paths();
    std::vector<FileId> moved;
    std::map<std::string, FileId> there;
    for (const auto& path : before) {
        there.emplace(path, static_cast<FileId>(there.size()));
        const auto at = std::ranges::lower_bound(now, path);
        moved.push_back(at != now.end() && *at == path ? static_cast<FileId>(at - now.begin())
                                                       : kNoFile);
    }
    cache::ResolutionEncoder encoder(stored, std::move(moved));
    const auto all = project.all();
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (changed.contains(now[i]) || !there.contains(now[i])) {
            encoder.add(all[i]);
        } else {
            encoder.keep(there.at(now[i]));
        }
    }
    return encoder.finish();
}

void expect_same_through_rounds(bool moves) {
    for (std::uint32_t seed = 1; seed <= 20; ++seed) {
        Project project(seed);
        auto stored = opened(cache::encode_resolutions(project.all()));
        auto before = project.paths();
        for (int round = 0; round < 40; ++round) {
            const auto changed = project.edit(moves);
            stored = opened(after(stored, before, project, changed));
            before = project.paths();
            ASSERT_EQ(resolutions_of(*stored), project.all()) << "seed " << seed << ", " << round;
        }
        // Whatever the rounds left behind, it is not much more than one written anew has.
        const auto fresh = opened(cache::encode_resolutions(project.all()));
        EXPECT_LE(stored->strings().size(), 2 * fresh->strings().size()) << "seed " << seed;
        EXPECT_LE(stored->sets().size(), 2 * fresh->sets().size() + 4) << "seed " << seed;
    }
}

TEST(EngineStoredResolutions, AFileThatIsKeptSaysWhatItSaid) {
    expect_same_through_rounds(false);
}

TEST(EngineStoredResolutions, AFileThatIsKeptSaysItOfTheSameFilesWhereverTheyAreNow) {
    expect_same_through_rounds(true);
}

TEST(EngineStoredResolutions, WhoAskedForANameIsFoundWithoutReadingAFile) {
    Project project(7);
    const auto all = project.all();
    const auto stored = opened(cache::encode_resolutions(all));
    std::map<std::string, std::vector<FileId>> consulting;
    std::map<std::string, std::vector<FileId>> waiting;
    for (FileId file = 0; file < all.size(); ++file) {
        for (const auto& name : all[file].consulted) {
            consulting[name].push_back(file);
        }
        for (const auto& stem :
             std::set(all[file].import_stems.begin(), all[file].import_stems.end())) {
            waiting[stem].push_back(file);
        }
    }
    ASSERT_FALSE(consulting.empty());
    for (const auto& [name, files] : consulting) {
        EXPECT_TRUE(std::ranges::equal(stored->consulting(name), files)) << name;
        EXPECT_TRUE(stored->waiting(name).empty()) << name;
    }
    for (const auto& [stem, files] : waiting) {
        EXPECT_TRUE(std::ranges::equal(stored->waiting(stem), files)) << stem;
    }
    EXPECT_TRUE(stored->consulting("nobody").empty());
}

TEST(EngineStoredResolutions, ANumberPastTheTablesIsRefusedWhenItIsOpened) {
    EXPECT_THROW((void)opened(std::string("\x01\x00", 2)), cache::CacheRejected);
    FileResolution file;
    file.consulted = {"a", "b"};
    std::string scratch;
    std::string plain(1, '\0');
    plain += cache::decode_cold_block(cache::encode_resolutions(std::vector{file}), scratch);
    ASSERT_EQ(opened(plain)->files(), 1U);
    // The last bytes of the one file: two names, as gaps, then no stem and three counts.
    auto wrong = plain;
    wrong[wrong.size() - 5] = '\x7e';
    EXPECT_THROW((void)opened(wrong), cache::CacheRejected);
}

} // namespace
} // namespace ulsp::test
