#include "index/index_layout.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/search/query_parse.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::search::normalize;

/// What PathWords::letters() keeps.
bool in_a_word(char c) {
    return analysis::extract::name_byte(c) && c != '_';
}

char upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

/// Every quoted string that follows `key` in a config document.
template <class Fn>
void quoted_after(std::string_view text, std::string_view key, Fn&& fn) {
    for (auto at = text.find(key); at != std::string_view::npos; at = text.find(key, at + 1)) {
        const auto open = text.find('"', at + key.size());
        const auto close = open == std::string_view::npos ? open : text.find('"', open + 1);
        if (close == std::string_view::npos) {
            return;
        }
        if (text.substr(at + key.size(), open - at - key.size()).find_first_not_of(" \t\r\n:=") ==
            std::string_view::npos) {
            fn(text.substr(open + 1, close - open - 1));
        }
    }
}

/// Adds what a config document calls its packages.
void read_config(const FileRecord& record, PathWords& out) {
    const std::string_view text = record.config;
    if (record.path.ends_with("go.mod")) {
        if (const auto at = text.find("module "); at != std::string_view::npos) {
            const auto name = text.substr(at + 7);
            out.go_modules.emplace_back(name.substr(0, name.find_first_of(" \t\r\n")));
        }
        return;
    }
    const auto declare = [&](std::string_view name) {
        if (const auto parts = spec_components(name); !parts.empty()) {
            out.declared.insert(PathWords::key(normalize(parts.front())));
            out.spelled.insert(PathWords::key(PathWords::letters(parts.front())));
        }
    };
    if (record.path.ends_with("package.json") || record.path.ends_with("composer.json")) {
        quoted_after(text, "\"name\"", declare);
    } else if (record.path.ends_with("Cargo.toml")) {
        quoted_after(text, "name", declare);
    } else if (const auto paths = text.find("\"paths\""); paths != std::string_view::npos) {
        // tsconfig.json: each alias is a key of `paths`. Not parsed, for one that somebody is in
        // the middle of writing has them too, and a word too many hides no use of a name.
        for (const auto part : spec_components(text.substr(paths))) {
            if (part.starts_with('"')) {
                out.declared.insert(PathWords::key(normalize(part)));
            }
        }
    }
}

/// `tillBox` of `till-box`.
std::string camel(std::string_view written) {
    std::string name;
    bool begins = false;
    for (const char c : written) {
        if (in_a_word(c)) {
            name += begins ? upper(c) : c;
            begins = false;
        } else {
            begins = !name.empty();
        }
    }
    return name;
}

/// `TillBox` of `till-box`.
std::string pascal(std::string_view written) {
    std::string name = camel(written);
    if (!name.empty()) {
        name.front() = upper(name.front());
    }
    return name;
}

/// Adds what a framework calls a file of scripts where nothing in the code imports it: `tillBox`
/// and `TillBox` for till-box.ts.
void add_handed_names(std::string_view stem, PathWords& out) {
    if (!std::ranges::all_of(stem, in_a_word)) {
        out.spelled.insert(PathWords::key(camel(stem)));
        out.spelled.insert(PathWords::key(pascal(stem)));
    }
}

/// The same of a component: `Till` for till.vue, and as Nuxt has it `StoreTill` and `TillBox` for
/// components/store/till.vue and components/till-box/index.vue.
void add_component_names(std::string_view path, PathWords& out) {
    constexpr std::string_view root = "components/";
    const auto last = path.rfind('/') + 1; // npos + 1 is 0
    const auto stem = path.substr(last, path.substr(last).find('.'));
    std::string name = pascal(stem);
    out.spelled.insert(PathWords::key(name));
    const auto at = path.starts_with(root) ? 0 : path.find("/components/") + 1;
    if (last == 0 || (at == 0 && !path.starts_with(root))) {
        return;
    }
    name = stem == "index" ? std::string{} : name;
    auto folders = path.substr(at + root.size(), last - at - root.size());
    while (!folders.empty()) { // each ends in its slash
        folders.remove_suffix(1);
        const auto begin = folders.rfind('/') + 1;
        name.insert(0, pascal(folders.substr(begin)));
        out.spelled.insert(PathWords::key(name));
        out.declared.insert(PathWords::key(normalize(name))); // no file is called so
        folders = folders.substr(0, begin);
    }
}

/// IndexLayout::words().
PathWords words_of(std::span<const RecordPtr> files, std::string_view group) {
    PathWords out;
    for (const auto& record : files) {
        if (record->is_config()) {
            read_config(*record, out);
            continue;
        }
        if (speech(record->language()) != group) {
            continue;
        }
        const std::string_view path = record->path;
        std::string above;
        for (std::size_t begin = 0; begin < path.size();) {
            const auto slash = std::min(path.find('/', begin), path.size());
            if (group == "python" && slash != path.size()) {
                out.folders.insert(PathWords::key(path.substr(0, slash)));
            }
            const auto segment = path.substr(begin, slash - begin);
            const bool last = slash == path.size();
            const auto called = last ? segment.substr(0, segment.find('.')) : segment;
            std::string word = normalize(called);
            out.spelled.insert(PathWords::key(PathWords::letters(called)));
            if (last && group == "typescript") {
                add_handed_names(called, out);
                if (const auto language = record->language();
                    language == "vue" || language == "svelte" || language == "astro") {
                    add_component_names(path, out);
                }
            }
            if (!above.empty()) {
                out.pairs.insert(PathWords::key(above.append("/").append(word)));
            }
            (last ? out.stems : out.dirs).insert(PathWords::key(word));
            above = std::move(word);
            begin = slash + 1;
        }
    }
    return out;
}

} // namespace

std::string PathWords::letters(std::string_view word) {
    std::string out;
    std::ranges::copy_if(word, std::back_inserter(out), in_a_word);
    return out;
}

std::vector<std::string_view> spec_components(std::string_view spec) {
    std::vector<std::string_view> out;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= spec.size(); ++i) {
        if (i == spec.size() ||
            std::string_view("./\\: \t\r\n{,*").find(spec[i]) != std::string_view::npos) {
            if (i > begin) {
                out.push_back(spec.substr(begin, i - begin));
            }
            begin = i + 1;
        }
    }
    return out;
}

bool IndexLayout::same(std::span<const RecordPtr> a, std::span<const RecordPtr> b) {
    return std::ranges::equal(a, b, [](const RecordPtr& x, const RecordPtr& y) {
        return x == y || (!x->is_config() && !y->is_config() && x->path == y->path &&
                          x->language() == y->language());
    });
}

const FileLanguages& IndexLayout::languages(std::span<const RecordPtr> files) {
    languages_read_.call([&] {
        FileLanguages read{.of = {}, .names = {""}};
        read.of.reserve(files.size());
        std::map<std::string_view, std::uint16_t> known;
        known.try_emplace(std::string_view{}, std::uint16_t{0});
        for (const auto& record : files) {
            const auto [it, fresh] = known.try_emplace(
                record->language(), static_cast<std::uint16_t>(read.names.size()));
            if (fresh) {
                read.names.emplace_back(record->language());
            }
            read.of.push_back(it->second);
        }
        languages_ = std::move(read);
    });
    return languages_;
}

const PathWords& IndexLayout::words(std::span<const RecordPtr> files, std::string_view group) {
    Words* found = nullptr;
    {
        const std::scoped_lock lock(mutex_);
        found = &words_[std::string(group)];
    }
    found->read.call([&] { found->words = words_of(files, group); });
    return found->words;
}

const analysis::resolve::RustCrates& IndexLayout::rust_crates(std::span<const RecordPtr> files) {
    rust_crates_read_.call([&] {
        std::vector<analysis::resolve::RustCrates::Source> sources;
        std::vector<analysis::resolve::RustCrates::Manifest> manifests;
        for (std::uint32_t file = 0; file < files.size(); ++file) {
            const FileRecord& record = *files[file];
            if (record.path.ends_with(".rs")) {
                sources.push_back({file, record.path});
            } else if (record.path == "Cargo.toml" || record.path.ends_with("/Cargo.toml")) {
                manifests.push_back({record.path, record.config});
            }
        }
        rust_crates_ = std::make_unique<analysis::resolve::RustCrates>(sources, manifests);
    });
    return *rust_crates_;
}

const analysis::resolve::ProjectConfig& IndexLayout::project(std::span<const RecordPtr> files,
                                                             const std::filesystem::path& root) {
    project_read_.call([&] {
        auto read = std::make_unique<analysis::resolve::ProjectConfig>(root.string());
        for (const auto& record : files) {
            // A compilation database says nothing of scripts, and may have as many megabytes.
            if (record->is_config() && !record->path.ends_with("compile_commands.json")) {
                (void)read->set(record->path,
                                record->config); // one that does not parse says nothing
            }
        }
        project_ = std::move(read);
    });
    return *project_;
}

} // namespace ulsp::indexer
