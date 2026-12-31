#include "analysis/resolve/project_config.hpp"

#include "package_targets.hpp"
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

std::string lower(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return out;
}

/// Whether a `moduleResolution` or a `module` is one of Node's own; nullopt: it is not said.
std::optional<bool> is_nodes(yyjson_val* option) {
    const auto said = lower(str(option));
    return said.empty() ? std::nullopt
                        : std::optional(said == "nodenext" || said.starts_with("node2") ||
                                        (said.starts_with("node1") && said != "node10"));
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

/// What holds for a directory. A `tsconfig.base.json` does for none by itself, and is not read.
bool tsconfig_name(std::string_view base) {
    return base == "tsconfig.json" || base == "jsconfig.json";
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

bool ProjectConfig::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return tsconfig_name(base) || base == "package.json" || base == "compile_commands.json" ||
           base == "composer.json";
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
    if (tsconfig_name(base)) {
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

void ProjectConfig::move_compiled(const std::function<std::string(std::string_view path)>& now) {
    for (auto& [dir, db] : compile_dbs_) {
        std::map<std::string, std::vector<std::string>, std::less<>> moved;
        for (auto& [file, dirs] : db.by_file) {
            if (auto path = now(file); path != file) {
                moved.insert_or_assign(std::move(path), std::move(dirs));
            } else { // one of a file that is gone is there where another moves to
                moved.try_emplace(std::move(path), std::move(dirs));
            }
        }
        db.by_file = std::move(moved);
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
    if (tsconfig_name(base)) {
        TsConfig ts;
        if (const auto ext = str(yyjson_obj_get(root, "extends")); ext.starts_with('.')) {
            const std::string whole = std::string(ext) + (ext.ends_with(".json") ? "" : ".json");
            if (tsconfig_name(paths::basename(whole))) { // else the one beside it is another
                ts.extends = relativize(dir, whole);
            }
        }
        yyjson_val* opts = yyjson_obj_get(root, "compilerOptions");
        if (const auto base_url = str(yyjson_obj_get(opts, "baseUrl")); !base_url.empty()) {
            ts.base_url = relativize(dir, base_url);
            ts.has_base_url = true;
        }
        ts.whole_paths = is_nodes(yyjson_obj_get(opts, "moduleResolution"));
        ts.whole_by_module = is_nodes(yyjson_obj_get(opts, "module"));
        const std::string& from = ts.has_base_url ? ts.base_url : dir;
        yyjson_val* const conditions = yyjson_obj_get(opts, "customConditions");
        ts.has_conditions = conditions != nullptr;
        auto each = yyjson_arr_iter_with(conditions);
        for (auto* c = yyjson_arr_iter_next(&each); c != nullptr; c = yyjson_arr_iter_next(&each)) {
            if (yyjson_is_str(c)) {
                ts.conditions.emplace_back(str(c));
            }
        }
        std::ranges::sort(ts.conditions);
        const auto listed = [&](const char* key, std::optional<std::vector<std::string>>& out) {
            auto* const list = yyjson_obj_get(root, key);
            if (!yyjson_is_arr(list)) {
                return;
            }
            out.emplace();
            auto each_path = yyjson_arr_iter_with(list);
            for (auto* p = yyjson_arr_iter_next(&each_path); p != nullptr;
                 p = yyjson_arr_iter_next(&each_path)) {
                if (auto here = workspace_dir(dir, str(p)); here && !str(p).empty()) {
                    out->push_back(*std::move(here));
                }
            }
        };
        listed("files", ts.files);
        listed("include", ts.include);
        listed("exclude", ts.exclude);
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
                             std::vector<PackageValue> values) {
            bool any = false;
            for (auto& value : values) {
                if (value.kind == PackageValue::Kind::file) {
                    value.path = value.external ? std::string{} : relativize(dir, value.path);
                    any = true;
                }
            }
            if (any) {
                names.push_back({.name = std::string(name), .values = std::move(values)});
            } else if (std::ranges::find(values, PackageValue::Kind::unread, &PackageValue::kind) ==
                       values.end()) {
                pkg.closed.emplace_back(name);
            }
        };
        yyjson_val* exports = yyjson_obj_get(root, "exports");
        bool subpaths = false; // else the whole value is the target of "."
        yyjson_val* key = nullptr;
        yyjson_obj_iter it = yyjson_obj_iter_with(exports);
        while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
            if (str(key).starts_with('.')) {
                subpaths = true;
                add(pkg.exports, str(key), package_values(yyjson_obj_iter_get_val(key)));
            }
        }
        if (!subpaths && exports != nullptr && !yyjson_is_null(exports)) { // null: as if absent
            add(pkg.exports, ".", package_values(exports));
        }
        most_specific_first(pkg.exports);
        yyjson_obj_iter own = yyjson_obj_iter_with(yyjson_obj_get(root, "imports"));
        while ((key = yyjson_obj_iter_next(&own)) != nullptr) {
            if (str(key).starts_with('#')) {
                auto values = package_values(yyjson_obj_iter_get_val(key));
                for (auto& value : values) {
                    value.external =
                        value.kind == PackageValue::Kind::file && !value.path.starts_with('.');
                }
                add(pkg.imports, str(key), std::move(values));
            }
        }
        most_specific_first(pkg.imports);
        pkg.modules = str(yyjson_obj_get(root, "type")) == "module";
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

ImportRules ProjectConfig::import_rules_for(std::string_view file) const {
    std::string_view dir = paths::dirname(file);
    auto at = tsconfigs_.find(dir);
    while (at == tsconfigs_.end() && !dir.empty()) {
        dir = paths::dirname(dir);
        at = tsconfigs_.find(dir);
    }
    ImportRules out;
    bool has_paths = false;
    bool has_conditions = false;
    // `extends` chains, bounded: a cycle in a user's tsconfig must not hang us.
    for (int depth = 0; depth <= 8 && at != tsconfigs_.end(); ++depth) {
        const auto& said = at->second;
        if (!out.base_url && said.has_base_url) {
            out.base_url = said.base_url;
        }
        if (!has_paths && said.has_paths) {
            out.paths = said.paths;
            has_paths = true;
        }
        if (!has_conditions && said.has_conditions) {
            out.conditions = said.conditions;
            has_conditions = true;
        }
        at =
            said.extends.empty() ? tsconfigs_.end() : tsconfigs_.find(paths::dirname(said.extends));
    }
    return out;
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
        const auto built_in = str(yyjson_obj_get(e, "directory"));
        const auto directory = relativize(dir, built_in);
        // A build outside of the workspace has an `inc` of its own, and `../ws/inc` for one here.
        const bool outside =
            !root_.empty() && built_in.starts_with('/') && !workspace_dir(dir, built_in);
        const auto from_there = [&](std::string_view path) {
            return outside && !path.starts_with('/')
                       ? "/" + paths::join("", std::string(built_in) + "/" + std::string(path))
                                   .value_or("")
                       : std::string(path);
        };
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
                if (auto rel = a.empty() ? std::nullopt : workspace_dir(directory, from_there(a))) {
                    if (db.all.size() < max_include_dirs && known.insert(*rel).second) {
                        db.all.push_back(*rel);
                    }
                    dirs.push_back(*std::move(rel));
                }
                break;
            }
        }
        // `@includes.rsp` may say more of them, and is not read.
        if (std::ranges::any_of(args, [](const auto& arg) { return arg.starts_with('@'); })) {
            continue;
        }
        // A file compiled twice keeps its first command.
        db.by_file.try_emplace(relativize(directory, from_there(str(yyjson_obj_get(e, "file")))),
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

const std::vector<std::string>* ProjectConfig::own_include_dirs(std::string_view file) const {
    for (const auto& [dir, db] : compile_dbs_) {
        if (const auto own = db.by_file.find(file); own != db.by_file.end()) {
            return &own->second;
        }
    }
    return nullptr;
}

const std::vector<std::string>& ProjectConfig::include_dirs_for(std::string_view file) const {
    const auto* own = own_include_dirs(file);
    return own != nullptr ? *own : all_include_dirs_;
}

} // namespace ulsp::analysis::resolve
