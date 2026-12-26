#include "engine/session/demand.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/trace.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <unordered_map>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t min_token = 3;
constexpr std::size_t scan_batch = 256;
constexpr std::size_t max_candidates_per_spec = 8;

bool ident_char(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$';
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view file_name(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string_view stem(std::string_view path) {
    const std::string_view name = file_name(path);
    const auto dot = name.find('.');
    return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
}

std::string_view dir_of(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// `a/b/../c/./d` -> `a/c/d`; nullopt when it climbs above the root.
std::optional<std::string> normalize(std::string_view path) {
    std::vector<std::string_view> parts;
    std::size_t at = 0;
    while (at <= path.size()) {
        const auto slash = std::min(path.find('/', at), path.size());
        const std::string_view part = path.substr(at, slash - at);
        if (part == "..") {
            if (parts.empty()) {
                return std::nullopt;
            }
            parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        at = slash + 1;
    }
    std::string out;
    for (const auto part : parts) {
        out += (out.empty() ? "" : "/") + std::string(part);
    }
    return out;
}

/// A named path as the table spells it: `:line` dropped, `./` and the root prefix stripped.
std::string named(std::string_view spec, const fs::path& root) {
    std::string path(spec);
    if (const auto colon = path.find(':'); colon != std::string::npos && colon > 1) {
        path.resize(colon);
    }
    const std::string prefix = core::path_to_utf8(root) + "/";
    if (path.starts_with(prefix)) {
        path.erase(0, prefix.size());
    }
    return normalize(path).value_or(path);
}

/// The number of `tokens` the file's bytes contain; 0 when unreadable.
std::size_t content_hits(const fs::path& root, const std::string& path,
                         std::span<const std::string> tokens, std::uint64_t max_bytes) {
    const auto file = core::MappedFile::open_beneath(root, core::path_from_utf8(path));
    if (!file || file.value().view().size() > max_bytes) {
        return 0;
    }
    const std::string_view text = file.value().view();
    return static_cast<std::size_t>(std::ranges::count_if(
        tokens, [&](const std::string& t) { return text.find(t) != std::string_view::npos; }));
}

std::vector<std::pair<std::size_t, std::string>>
scan_contents(std::span<const std::string> paths, const fs::path& root,
              std::span<const std::string> tokens, const DemandLimits& limits,
              core::BackgroundPool& pool, const std::stop_token& stop) {
    std::vector<std::size_t> hits(paths.size(), 0);
    std::vector<core::TaskHandle> handles;
    for (std::size_t begin = 0; begin < paths.size(); begin += scan_batch) {
        const std::size_t end = std::min(paths.size(), begin + scan_batch);
        handles.push_back(pool.submit(end - begin, [&, begin, end](const std::stop_token& own) {
            for (std::size_t i = begin; i < end && !own.stop_requested() && !stop.stop_requested();
                 ++i) {
                hits[i] = content_hits(root, paths[i], tokens, limits.max_scan_file_bytes);
            }
        }));
    }
    for (const auto& handle : handles) {
        handle.wait();
    }
    std::vector<std::pair<std::size_t, std::string>> found;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (hits[i] != 0) {
            found.emplace_back(hits[i], paths[i]);
        }
    }
    // Most tokens matched first; then shorter paths (closer to the root).
    std::ranges::sort(found, [](const auto& a, const auto& b) {
        return a.first != b.first
                   ? a.first > b.first
                   : std::pair(a.second.size(), a.second) < std::pair(b.second.size(), b.second);
    });
    return found;
}

std::size_t shared_dirs(std::string_view a, std::string_view b) {
    std::size_t shared = 0;
    std::size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) {
        if (a[i] == '/') {
            ++shared;
        }
        ++i;
    }
    return shared;
}

/// Last segment of a module spec: `os.path` -> `path`, `std::io` -> `io`, `@s/pkg/sub` -> `sub`.
std::string_view last_segment(std::string_view spec) {
    std::size_t end = spec.size();
    while (end > 0 && !ident_char(spec[end - 1])) {
        --end;
    }
    std::size_t begin = end;
    while (begin > 0 && (ident_char(spec[begin - 1]) || spec[begin - 1] == '-')) {
        --begin;
    }
    return spec.substr(begin, end - begin);
}

class PathResolver {
public:
    explicit PathResolver(std::span<const std::string> live) {
        for (const std::string& path : live) {
            by_stem_[std::string(stem(path))].push_back(&path);
            const std::string_view dir = dir_of(path);
            by_dir_name_[std::string(file_name(dir))].push_back(&path);
            const auto dot = file_name(path).find('.');
            const std::string bare =
                dot == std::string_view::npos
                    ? path
                    : path.substr(0, path.size() - file_name(path).size() + dot);
            by_bare_[bare].push_back(&path);
        }
    }

    void resolve(std::string_view importer, std::string_view spec, std::vector<std::string>& out) {
        if (spec.starts_with(".")) {
            const auto joined = normalize(std::string(dir_of(importer)) + "/" + std::string(spec));
            if (!joined) {
                return;
            }
            add(by_bare_, *joined, out);
            add(by_bare_, *joined + "/index", out);
            add(by_bare_, *joined + "/__init__", out);
            add(by_bare_, *joined + "/mod", out);
            return;
        }
        const std::string_view last = last_segment(spec);
        if (last.size() < 2) {
            return;
        }
        add(by_stem_, std::string(last), out);
        add(by_dir_name_, std::string(last), out);
    }

private:
    using Index = std::unordered_map<std::string, std::vector<const std::string*>>;

    static void add(const Index& index, const std::string& key, std::vector<std::string>& out) {
        const auto it = index.find(key);
        if (it == index.end()) {
            return;
        }
        const std::size_t take = std::min(it->second.size(), max_candidates_per_spec);
        for (std::size_t i = 0; i < take; ++i) {
            out.push_back(*it->second[i]);
        }
    }

    Index by_stem_;
    Index by_dir_name_;
    Index by_bare_;
};

} // namespace

std::vector<std::string> query_tokens(std::string_view query) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && !ident_char(query[i])) {
            ++i;
        }
        const std::size_t begin = i;
        while (i < query.size() && ident_char(query[i])) {
            ++i;
        }
        std::string token(query.substr(begin, i - begin));
        if (token.size() >= min_token && std::ranges::find(out, token) == out.end()) {
            out.push_back(std::move(token));
        }
    }
    return out;
}

PathSet select_seed(std::span<const std::string> live_paths, const fs::path& root,
                    const Demand& demand, const DemandLimits& limits, core::BackgroundPool& pool,
                    const std::stop_token& stop) {
    PathSet seed;
    for (const std::string& spec : demand.paths) {
        const std::string path = named(spec, root);
        if (std::ranges::binary_search(live_paths, path)) {
            seed.insert(path);
            continue;
        }
        for (const std::string& live : live_paths) { // a suffix: `a.ts`, `src/a.ts`
            if (live.ends_with("/" + path)) {
                seed.insert(live);
            }
        }
    }
    for (auto& path : indexer::files_of_trace(demand.trace, live_paths, root)) {
        seed.insert(std::move(path));
    }
    const std::vector<std::string> tokens = query_tokens(demand.query);
    if (tokens.empty()) {
        return seed;
    }
    const auto full = [&] { return seed.size() >= limits.max_files; };
    std::vector<std::string> lowered;
    lowered.reserve(tokens.size());
    for (const auto& t : tokens) {
        lowered.push_back(lower(t));
    }
    for (const std::string& path : live_paths) {
        if (full()) {
            return seed;
        }
        const std::string name = lower(stem(path));
        if (std::ranges::any_of(
                lowered, [&](const std::string& t) { return name.find(t) != std::string::npos; })) {
            seed.insert(path);
        }
    }
    for (auto& [hits, path] : scan_contents(live_paths, root, tokens, limits, pool, stop)) {
        if (full()) {
            break;
        }
        seed.insert(std::move(path));
    }
    return seed;
}

PathSet import_neighbours(std::span<const std::string> live_paths,
                          const indexer::IndexSnapshot& snap, const PathSet& from,
                          std::size_t max) {
    PathResolver resolver(live_paths);
    PathSet out;
    std::vector<std::string> candidates;
    for (const std::string& path : from) {
        const auto file = snap.file_index(path);
        if (!file) {
            continue;
        }
        const auto& record = snap.files()[*file];
        if (record->is_config()) {
            continue;
        }
        const auto& facts = record->extracted->facts();
        for (std::size_t i = 0; i < facts.imports.size(); ++i) {
            candidates.clear();
            resolver.resolve(path, facts.str(facts.imports.spec[i]), candidates);
            for (std::string& candidate : candidates) {
                if (out.size() >= max) {
                    return out;
                }
                if (!from.contains(candidate)) {
                    out.insert(std::move(candidate));
                }
            }
        }
    }
    return out;
}

std::vector<std::string> prioritize(std::span<const std::string> pending, const PathSet& focus) {
    std::vector<std::pair<std::size_t, std::string_view>> scored;
    scored.reserve(pending.size());
    for (const std::string& path : pending) {
        std::size_t best = 0;
        for (const std::string& f : focus) {
            best = std::max(best, shared_dirs(path, f));
        }
        scored.emplace_back(best, path);
    }
    std::ranges::stable_sort(scored, [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::vector<std::string> out;
    out.reserve(scored.size());
    for (const auto& [score, path] : scored) {
        out.emplace_back(path);
    }
    return out;
}

void BulkOrder::focus(PathSet files) {
    focus_ = std::move(files);
    ordered_.clear();
    at_ = 0;
}

PathSet BulkOrder::next(const PathSet& pending, std::size_t n) {
    PathSet chunk;
    for (bool again = true; chunk.empty() && again;) {
        if (at_ == ordered_.size()) {
            ordered_ = prioritize(std::vector<std::string>(pending.begin(), pending.end()), focus_);
            at_ = 0;
            again = false; // all of it is pending: this round finds some, or there is none
        }
        for (; at_ < ordered_.size() && chunk.size() < n; ++at_) {
            if (pending.contains(ordered_[at_])) { // else a request took it
                chunk.insert(ordered_[at_]);
            }
        }
    }
    return chunk;
}

} // namespace ulsp::session
