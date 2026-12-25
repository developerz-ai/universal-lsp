#include "analysis/resolve/project_config.hpp"

#include "paths.hpp"

#include <yyjson.h>

#include <algorithm>
#include <functional>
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

// `exports` value -> the first usable target among the conditions a source
// tree is most likely to point at.
std::string_view export_target(yyjson_val* v, int depth = 0) {
    if (yyjson_is_str(v)) {
        return str(v);
    }
    if (!yyjson_is_obj(v) || depth == kMaxConditions) {
        return {};
    }
    for (const char* cond : {"source", "import", "default", "require", "types", "node"}) {
        if (const auto t = export_target(yyjson_obj_get(v, cond), depth + 1); !t.empty()) {
            return t;
        }
    }
    return {};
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

bool ProjectConfig::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return base == "tsconfig.json" || base == "jsconfig.json" || base == "package.json" ||
           base == "go.mod" || base == "compile_commands.json" || base == "composer.json";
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
    } else if (base == "go.mod") {
        go_modules_.erase(key);
    } else if (base == "compile_commands.json") {
        compile_dbs_.erase(key);
        merge_include_dirs();
    } else if (base == "composer.json") {
        composer_.erase(key);
    }
}

core::Result<bool> ProjectConfig::set(std::string_view path, std::string_view content) {
    remove(path);
    const std::string dir(paths::dirname(path));
    const auto base = paths::basename(path);
    if (base == "go.mod") {
        for (std::size_t at = 0; at < content.size();) {
            auto end = content.find('\n', at);
            end = end == std::string_view::npos ? content.size() : end;
            auto line = content.substr(at, end - at);
            at = end + 1;
            if (line.starts_with("module ")) {
                line.remove_prefix(7);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
                    line.remove_suffix(1);
                }
                go_modules_[dir] = std::string(line);
                return true;
            }
        }
        return core::fail(bad(path, "no `module` line"));
    }
    const Doc doc = parse_json(content);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    if (root == nullptr) {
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
        yyjson_val* key = nullptr;
        yyjson_obj_iter it = yyjson_obj_iter_with(yyjson_obj_get(opts, "paths"));
        while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
            std::vector<std::string> targets;
            std::size_t i = 0;
            std::size_t n = 0;
            yyjson_val* t = nullptr;
            yyjson_arr_foreach(yyjson_obj_iter_get_val(key), i, n, t) {
                targets.push_back(relativize(from, str(t)));
            }
            ts.paths.emplace_back(std::string(str(key)), std::move(targets));
        }
        tsconfigs_[dir] = std::move(ts);
    } else if (base == "package.json") {
        PackageJson pkg;
        pkg.dir = dir;
        pkg.name = std::string(str(yyjson_obj_get(root, "name")));
        yyjson_val* exports = yyjson_obj_get(root, "exports");
        if (const auto t = export_target(exports); !t.empty() && !yyjson_is_obj(exports)) {
            pkg.exports.emplace_back(".", relativize(dir, t));
        } else if (yyjson_is_obj(exports)) {
            yyjson_val* key = nullptr;
            yyjson_obj_iter it = yyjson_obj_iter_with(exports);
            bool conditions_only = true;
            while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
                const auto sub = str(key);
                if (sub.starts_with('.')) {
                    conditions_only = false;
                    if (const auto target = export_target(yyjson_obj_iter_get_val(key));
                        !target.empty()) {
                        pkg.exports.emplace_back(std::string(sub), relativize(dir, target));
                    }
                }
            }
            if (conditions_only) {
                pkg.exports.emplace_back(".", relativize(dir, export_target(exports)));
            }
        }
        yyjson_val* own = nullptr;
        yyjson_obj_iter names = yyjson_obj_iter_with(yyjson_obj_get(root, "imports"));
        while ((own = yyjson_obj_iter_next(&names)) != nullptr) {
            const auto target = export_target(yyjson_obj_iter_get_val(own));
            if (str(own).starts_with('#') && target.starts_with('.')) { // else another package
                pkg.imports.emplace_back(std::string(str(own)), relativize(dir, target));
            }
        }
        for (const char* field : {"source", "module", "main", "types"}) {
            if (const auto m = str(yyjson_obj_get(root, field)); !m.empty()) {
                pkg.main = relativize(dir, m);
                break;
            }
        }
        packages_[dir] = std::move(pkg);
    } else if (base == "compile_commands.json") {
        compile_dbs_[dir] = read_compile_db(dir, root);
        merge_include_dirs();
    } else if (base == "composer.json") {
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
        composer_[dir] = std::move(rules);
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
                if (merged.paths.empty()) {
                    merged.paths = parent->second.paths;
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

std::pair<std::string_view, std::string_view>
ProjectConfig::go_module_for(std::string_view file) const {
    std::string_view dir = paths::dirname(file);
    while (true) {
        if (const auto it = go_modules_.find(dir); it != go_modules_.end()) {
            return {it->second, it->first};
        }
        if (dir.empty()) {
            return {};
        }
        dir = paths::dirname(dir);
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
