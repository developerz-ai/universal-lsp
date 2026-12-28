#include "analysis/resolve/project_config.hpp"

#include "paths.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <memory>
#include <unordered_set>

namespace ulsp::analysis::resolve {
namespace {

struct DocFree {
    void operator()(yyjson_doc* d) const noexcept { yyjson_doc_free(d); }
};

using Doc = std::unique_ptr<yyjson_doc, DocFree>;

core::ConfigError bad(std::string_view path, std::string_view why) {
    return {"resolve::ProjectConfig::set", std::string(path) + ": " + std::string(why),
            "fix the file; until then imports it governs resolve without it"};
}

std::string_view str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                            : std::string_view{};
}

// tsconfig.json is JSONC: comments and trailing commas are legal there.
Doc parse_json(std::string_view content) {
    // yyjson only reads the buffer when YYJSON_READ_INSITU is not set.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* data = const_cast<char*>(content.data());
    return Doc(yyjson_read_opts(data, content.size(),
                                YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
                                nullptr, nullptr));
}

/// Conditions nested deeper name no target: Node's own nest two or three, and a
/// file that nests a hundred thousand must not recurse the stack away.
constexpr int kMaxConditions = 16;

/// The conditions that Node and TypeScript know by themselves. Which of them an import meets is not
/// known here, so those written up to `default` are tried in the order in which a tree of sources
/// is most likely to have their file, not in the file's.
constexpr std::array kConditions{std::string_view{"source"},  std::string_view{"import"},
                                 std::string_view{"default"}, std::string_view{"require"},
                                 std::string_view{"types"},   std::string_view{"node"}};

/// Each target of a name is looked for in each import of it.
constexpr std::size_t kMaxTargets = 32;

/// Whether each import that comes to `v` ends there: Node goes on where nothing in it is met.
bool ends(yyjson_val* v) {
    while (yyjson_is_obj(v)) {
        v = yyjson_obj_get(v, "default");
    }
    return v != nullptr;
}

/// Adds every target in `v`, a value of `exports` or `imports`; `own` are the conditions around it
/// that are not in kConditions.
void add_targets(yyjson_val* v, std::vector<std::string_view>& own, int depth,
                 std::vector<PackageTarget>& out) {
    if (out.size() == kMaxTargets && !own.empty()) {
        return;
    }
    if (const auto path = str(v); !path.empty()) {
        // One under no condition of its own goes before the others, so the cap takes it last.
        const auto conditional = [](const PackageTarget& t) { return !t.conditions.empty(); };
        const auto at = own.empty() ? std::ranges::find_if(out, conditional) : out.end();
        out.insert(at,
                   PackageTarget{.path = std::string(path),
                                 .conditions = std::vector<std::string>(own.begin(), own.end())});
        if (out.size() > kMaxTargets) {
            out.pop_back();
        }
        return;
    }
    if (!yyjson_is_obj(v) || depth == kMaxConditions) {
        return;
    }
    // One of its own that counts is one the project names, which is no guess: those go first, in
    // the order of the file. None that is written after such a `default` is ever reached.
    std::array<yyjson_val*, kConditions.size()> known{};
    bool reached = true;
    yyjson_obj_iter it = yyjson_obj_iter_with(v);
    for (yyjson_val* key = nullptr; reached && (key = yyjson_obj_iter_next(&it)) != nullptr;) {
        yyjson_val* const value = yyjson_obj_iter_get_val(key);
        const auto at = std::ranges::find(kConditions, str(key)) - kConditions.begin();
        if (at < std::ssize(known)) {
            known.at(static_cast<std::size_t>(at)) = value;
        } else {
            own.push_back(str(key));
            add_targets(value, own, depth + 1, out);
            own.pop_back();
        }
        reached = str(key) != "default" || !ends(value);
    }
    for (yyjson_val* const value : known) {
        add_targets(value, own, depth + 1, out);
    }
}

std::vector<PackageTarget> targets_of(yyjson_val* v) {
    std::vector<PackageTarget> out;
    std::vector<std::string_view> own;
    add_targets(v, own, 0, out);
    return out;
}

/// A name without a `*` first, then the longest text before it, then the longest, as Node looks.
void most_specific_first(std::vector<PackageName>& names) {
    std::ranges::stable_sort(names, std::greater<>{}, [](const PackageName& n) {
        return std::pair{n.name.find('*'), n.name.size()};
    });
}

/// Keeps `next` as what the document in `dir` says: whether that is anything else than before.
template <class T>
bool keep(std::map<std::string, T, std::less<>>& held, const std::string& dir, T next) {
    const auto [at, added] = held.try_emplace(dir);
    const bool changed = added || at->second != next;
    at->second = std::move(next);
    return changed;
}

std::vector<std::string> split_command(std::string_view command) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    for (const char c : command) {
        if (quote != 0) {
            if (c == quote) {
                quote = 0;
            } else {
                cur += c;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == ' ' || c == '\t') {
            if (!cur.empty()) {
                out.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) {
        out.push_back(std::move(cur));
    }
    return out;
}

} // namespace

std::vector<Choice> choices(const PackageName& name, const TsConfig& project) {
    std::vector<Choice> out;
    out.reserve(name.targets.size());
    for (const auto& target : name.targets) {
        const auto unmet = std::ranges::count_if(target.conditions, [&](const std::string& c) {
            return std::ranges::find(project.conditions, c) == project.conditions.end();
        });
        out.push_back({.target = &target, .unmet = unmet});
    }
    std::ranges::stable_sort(
        out, {}, [](const Choice& c) { return std::pair{c.unmet, c.target->conditions.empty()}; });
    return out;
}

bool ProjectConfig::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return base == "tsconfig.json" || base == "jsconfig.json" || base == "package.json" ||
           base == "compile_commands.json" || base == "composer.json";
}

std::optional<std::string> ProjectConfig::workspace_dir(std::string_view dir,
                                                        std::string_view path) const {
    if (!path.starts_with('/')) {
        return paths::join(dir, path);
    }
    if (root_.empty()) {
        return std::nullopt;
    }
    std::string_view root = root_;
    while (root.ends_with('/')) {
        root.remove_suffix(1); // "/" itself becomes "": every absolute path is under it
    }
    if (!path.starts_with(root) || (path.size() > root.size() && path[root.size()] != '/')) {
        return std::nullopt;
    }
    auto rest = path.substr(root.size());
    while (rest.starts_with('/')) {
        rest.remove_prefix(1);
    }
    return paths::join("", rest);
}

std::string ProjectConfig::relativize(std::string_view dir, std::string_view path) const {
    if (path.starts_with('/')) {
        if (root_.empty() || !path.starts_with(root_)) {
            return {};
        }
        path.remove_prefix(root_.size());
        while (path.starts_with('/')) {
            path.remove_prefix(1);
        }
        return paths::join("", path).value_or("");
    }
    return paths::join(dir, path).value_or("");
}

void ProjectConfig::remove(std::string_view path) {
    const std::string key(paths::dirname(path));
    const auto base = paths::basename(path);
    if (base == "tsconfig.json" || base == "jsconfig.json") {
        tsconfigs_.erase(key);
    } else if (base == "package.json") {
        packages_.erase(key);
    } else if (base == "compile_commands.json") {
        compile_dbs_.erase(key);
        merge_include_dirs();
    } else if (base == "composer.json") {
        composer_.erase(key);
    }
}

core::Result<bool> ProjectConfig::set(std::string_view path, std::string_view content) {
    const std::string dir(paths::dirname(path));
    const auto base = paths::basename(path);
    const Doc doc = parse_json(content);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    if (root == nullptr) {
        remove(path);
        return core::fail(bad(path, "not valid JSON"));
    }
    if (base == "tsconfig.json" || base == "jsconfig.json") {
        TsConfig ts;
        if (const auto ext = str(yyjson_obj_get(root, "extends")); ext.starts_with('.')) {
            ts.extends = relativize(dir, ext);
        }
        yyjson_val* opts = yyjson_obj_get(root, "compilerOptions");
        if (const auto base_url = str(yyjson_obj_get(opts, "baseUrl")); !base_url.empty()) {
            ts.base_url = relativize(dir, base_url);
            ts.has_base_url = true;
        }
        const std::string& from = ts.has_base_url ? ts.base_url : dir;
        yyjson_val* const conditions = yyjson_obj_get(opts, "customConditions");
        ts.has_conditions = conditions != nullptr;
        auto each = yyjson_arr_iter_with(conditions);
        for (auto* c = yyjson_arr_iter_next(&each); c != nullptr; c = yyjson_arr_iter_next(&each)) {
            if (yyjson_is_str(c)) {
                ts.conditions.emplace_back(str(c));
            }
        }
        yyjson_val* const mapped = yyjson_obj_get(opts, "paths");
        ts.has_paths = mapped != nullptr;
        yyjson_obj_iter it = yyjson_obj_iter_with(mapped);
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&it)) != nullptr;) {
            std::vector<std::string> targets;
            std::size_t i = 0;
            std::size_t n = 0;
            yyjson_val* t = nullptr;
            yyjson_arr_foreach(yyjson_obj_iter_get_val(key), i, n, t) {
                targets.push_back(relativize(from, str(t)));
            }
            ts.paths.emplace_back(std::string(str(key)), std::move(targets));
        }
        return keep(tsconfigs_, dir, std::move(ts));
    }
    if (base == "package.json") {
        PackageJson pkg;
        pkg.dir = dir;
        pkg.name = std::string(str(yyjson_obj_get(root, "name")));
        const auto add = [&](std::vector<PackageName>& names, std::string_view name,
                             std::vector<PackageTarget> targets) {
            for (auto& target : targets) {
                target.path = target.external ? std::string{} : relativize(dir, target.path);
            }
            if (!targets.empty()) {
                names.push_back({.name = std::string(name), .targets = std::move(targets)});
            }
        };
        yyjson_val* exports = yyjson_obj_get(root, "exports");
        bool subpaths = false; // else the whole value is the target of "."
        yyjson_val* key = nullptr;
        yyjson_obj_iter it = yyjson_obj_iter_with(exports);
        while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
            if (str(key).starts_with('.')) {
                subpaths = true;
                add(pkg.exports, str(key), targets_of(yyjson_obj_iter_get_val(key)));
            }
        }
        if (!subpaths) {
            add(pkg.exports, ".", targets_of(exports));
        }
        most_specific_first(pkg.exports);
        yyjson_obj_iter own = yyjson_obj_iter_with(yyjson_obj_get(root, "imports"));
        while ((key = yyjson_obj_iter_next(&own)) != nullptr) {
            if (str(key).starts_with('#')) {
                auto targets = targets_of(yyjson_obj_iter_get_val(key));
                for (auto& target : targets) {
                    target.external = !target.path.starts_with('.');
                }
                add(pkg.imports, str(key), std::move(targets));
            }
        }
        most_specific_first(pkg.imports);
        for (const char* field : {"source", "module", "main", "types"}) {
            if (const auto m = str(yyjson_obj_get(root, field)); !m.empty()) {
                pkg.main = relativize(dir, m);
                break;
            }
        }
        return keep(packages_, dir, std::move(pkg));
    }
    if (base == "compile_commands.json") {
        const bool changed = keep(compile_dbs_, dir, read_compile_db(dir, root));
        merge_include_dirs();
        return changed;
    }
    if (base == "composer.json") {
        std::vector<Psr4> rules;
        for (const char* section : {"autoload", "autoload-dev"}) {
            yyjson_val* key = nullptr;
            yyjson_obj_iter it =
                yyjson_obj_iter_with(yyjson_obj_get(yyjson_obj_get(root, section), "psr-4"));
            while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
                yyjson_val* v = yyjson_obj_iter_get_val(key);
                // "Acme\\": "src/" or ["src/", "lib/"]
                const auto add = [&](yyjson_val* d) {
                    // A directory outside the workspace maps nothing here; the
                    // workspace root itself ("", "../" from a subdir, the
                    // root's absolute path) is a valid "" directory.
                    if (auto rel = workspace_dir(dir, str(d)); yyjson_is_str(d) && rel) {
                        rules.push_back({.prefix = std::string(str(key)), .dir = std::move(*rel)});
                    }
                };
                if (yyjson_is_arr(v)) {
                    std::size_t i = 0;
                    std::size_t n = 0;
                    yyjson_val* d = nullptr;
                    yyjson_arr_foreach(v, i, n, d) {
                        add(d);
                    }
                } else {
                    add(v);
                }
            }
        }
        std::ranges::stable_sort(rules, std::greater<>{},
                                 [](const Psr4& r) { return r.prefix.size(); });
        return keep(composer_, dir, std::move(rules));
    }
    return true;
}

TsConfig ProjectConfig::tsconfig_for(std::string_view file) const {
    std::string_view dir = paths::dirname(file);
    while (true) {
        if (const auto it = tsconfigs_.find(dir); it != tsconfigs_.end()) {
            TsConfig merged = it->second;
            // `extends` chains, bounded: a cycle in a user's tsconfig must not hang us.
            std::string next = merged.extends;
            for (int depth = 0; depth < 8 && !next.empty(); ++depth) {
                const auto parent = tsconfigs_.find(paths::dirname(next));
                if (parent == tsconfigs_.end()) {
                    break;
                }
                if (!merged.has_base_url && parent->second.has_base_url) {
                    merged.base_url = parent->second.base_url;
                    merged.has_base_url = true;
                }
                if (!merged.has_paths && parent->second.has_paths) {
                    merged.paths = parent->second.paths;
                    merged.has_paths = true;
                }
                if (!merged.has_conditions && parent->second.has_conditions) {
                    merged.conditions = parent->second.conditions;
                    merged.has_conditions = true;
                }
                next = parent->second.extends;
            }
            return merged;
        }
        if (dir.empty()) {
            return {};
        }
        dir = paths::dirname(dir);
    }
}

const PackageJson* ProjectConfig::package_named(std::string_view name) const {
    for (const auto& [dir, pkg] : packages_) {
        if (pkg.name == name) {
            return &pkg;
        }
    }
    return nullptr;
}

const PackageJson* ProjectConfig::package_around(std::string_view file) const {
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        if (const auto it = packages_.find(dir); it != packages_.end()) {
            return &it->second;
        }
        if (dir.empty()) {
            return nullptr;
        }
    }
}

const std::vector<Psr4>& ProjectConfig::psr4_for(std::string_view file) const {
    static const std::vector<Psr4> none;
    std::string_view dir = paths::dirname(file);
    while (true) {
        if (const auto it = composer_.find(dir); it != composer_.end()) {
            return it->second;
        }
        if (dir.empty()) {
            return none;
        }
        dir = paths::dirname(dir);
    }
}

CompileDb ProjectConfig::read_compile_db(std::string_view dir, yyjson_val* root) const {
    CompileDb db;
    std::unordered_set<std::string> known; // db.all
    std::size_t i = 0;
    std::size_t n = 0;
    yyjson_val* e = nullptr;
    yyjson_arr_foreach(root, i, n, e) {
        const auto directory = relativize(dir, str(yyjson_obj_get(e, "directory")));
        std::vector<std::string> args;
        if (yyjson_val* a = yyjson_obj_get(e, "arguments"); yyjson_is_arr(a)) {
            std::size_t k = 0;
            std::size_t m = 0;
            yyjson_val* v = nullptr;
            yyjson_arr_foreach(a, k, m, v) {
                args.emplace_back(str(v));
            }
        } else {
            args = split_command(str(yyjson_obj_get(e, "command")));
        }
        std::vector<std::string> dirs;
        for (std::size_t k = 0; k < args.size() && dirs.size() < max_include_dirs; ++k) {
            for (const std::string_view flag : {"-I", "-iquote", "-isystem"}) {
                std::string_view a = args[k];
                if (!a.starts_with(flag)) {
                    continue;
                }
                a.remove_prefix(flag.size());
                if (a.empty() && k + 1 < args.size()) {
                    a = args[++k];
                }
                if (auto rel = relativize(directory, a); !rel.empty() || a == ".") {
                    if (db.all.size() < max_include_dirs && known.insert(rel).second) {
                        db.all.push_back(rel);
                    }
                    dirs.push_back(std::move(rel));
                }
                break;
            }
        }
        // A file compiled twice keeps its first command.
        db.by_file.try_emplace(relativize(directory, str(yyjson_obj_get(e, "file"))),
                               std::move(dirs));
    }
    return db;
}

void ProjectConfig::merge_include_dirs() {
    all_include_dirs_.clear();
    std::unordered_set<std::string_view> known;
    for (const auto& [dir, db] : compile_dbs_) {
        for (const auto& inc : db.all) {
            if (all_include_dirs_.size() < max_include_dirs && known.insert(inc).second) {
                all_include_dirs_.push_back(inc);
            }
        }
    }
}

const std::vector<std::string>& ProjectConfig::include_dirs_for(std::string_view file) const {
    for (const auto& [dir, db] : compile_dbs_) {
        if (const auto own = db.by_file.find(file); own != db.by_file.end()) {
            return own->second;
        }
    }
    return all_include_dirs_;
}

} // namespace ulsp::analysis::resolve
