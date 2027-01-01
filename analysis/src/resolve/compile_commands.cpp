// compile_commands.json: in which directories a file is told to look for its headers.
#include "analysis/resolve/project_config.hpp"
#include "paths.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// The first is for `"till.h"` alone. A compiler goes through all directories of the one before it
/// looks in those of the next, however the command mixes them.
constexpr std::array<std::string_view, 3> kIncludeFlags{"-iquote", "-I", "-isystem"};

struct IncludeDir {
    std::size_t flag = 0; // of kIncludeFlags
    std::string path;
};

std::string_view str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                            : std::string_view{};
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

/// Those of many commands, each once.
class EveryDir {
public:
    void add(const IncludeDirs& dirs) {
        into(all_, dirs.all);
        into(angled_, dirs.angled ? *dirs.angled : dirs.all);
    }

    IncludeDirs take() && {
        IncludeDirs out{.all = std::move(all_.paths), .angled = {}};
        if (angled_.paths != out.all) {
            out.angled = std::move(angled_.paths);
        }
        return out;
    }

private:
    struct Dirs {
        std::vector<std::string> paths;
        std::unordered_set<std::string> known;
    };

    static void into(Dirs& dirs, const std::vector<std::string>& more) {
        for (const auto& path : more) {
            if (dirs.paths.size() < ProjectConfig::max_include_dirs &&
                dirs.known.insert(path).second) {
                dirs.paths.push_back(path);
            }
        }
    }

    Dirs all_;
    Dirs angled_;
};

/// Those of one command, `given` as they are written in it. GCC and clang pass over an `-I` of a
/// directory that is an `-isystem` too, so it is looked in with those.
IncludeDirs of_command(std::vector<IncludeDir> given) {
    IncludeDirs out;
    std::unordered_set<std::string> systems;
    for (const auto& each : given) {
        if (kIncludeFlags.at(each.flag) == "-isystem") {
            systems.insert(each.path);
        }
    }
    std::erase_if(given, [&](const IncludeDir& each) {
        return kIncludeFlags.at(each.flag) == "-I" && systems.contains(each.path);
    });
    std::ranges::stable_sort(given, {}, &IncludeDir::flag);
    const auto quoted = std::ranges::count(given, std::size_t{0}, &IncludeDir::flag);
    std::ranges::transform(given, std::back_inserter(out.all),
                           [](IncludeDir& each) { return std::move(each.path); });
    if (quoted != 0) {
        out.angled.emplace(out.all.begin() + quoted, out.all.end());
    }
    return out;
}

} // namespace

CompileDb ProjectConfig::read_compile_db(std::string_view dir, yyjson_val* root) const {
    CompileDb db;
    EveryDir every;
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
        std::vector<IncludeDir> given;
        for (std::size_t k = 0; k < args.size() && given.size() < max_include_dirs; ++k) {
            const auto flag = std::ranges::find_if(kIncludeFlags, [&](std::string_view each) {
                return std::string_view(args[k]).starts_with(each);
            });
            if (flag == kIncludeFlags.end()) {
                continue;
            }
            auto path = std::string_view(args[k]).substr(flag->size());
            if (path.empty() && k + 1 < args.size()) {
                path = args[++k];
            }
            if (path.empty()) {
                continue;
            }
            const auto said = from_there(path);
            auto here = workspace_dir(directory, said);
            if (!here) {
                std::string whole;
                if (!said.starts_with('/')) {
                    whole = root_;
                    whole.append("/").append(directory).append("/");
                }
                whole += said;
                here = "/" + paths::join("", whole).value_or("");
            }
            given.push_back({.flag = static_cast<std::size_t>(flag - kIncludeFlags.begin()),
                             .path = *std::move(here)});
        }
        auto dirs = of_command(std::move(given));
        every.add(dirs);
        // `@includes.rsp` may say more of them, and is not read.
        if (std::ranges::any_of(args, [](const auto& arg) { return arg.starts_with('@'); })) {
            continue;
        }
        // A file compiled twice keeps its first command.
        db.by_file.try_emplace(relativize(directory, from_there(str(yyjson_obj_get(e, "file")))),
                               std::move(dirs));
    }
    db.all = std::move(every).take();
    return db;
}

void ProjectConfig::merge_include_dirs() {
    EveryDir every;
    for (const auto& [dir, db] : compile_dbs_) {
        every.add(db.all);
    }
    all_include_dirs_ = std::move(every).take();
}

void ProjectConfig::move_compiled(const std::function<std::string(std::string_view path)>& now) {
    std::set<std::string> taken; // where a file comes to be
    for (const auto& [dir, db] : compile_dbs_) {
        for (const auto& [file, dirs] : db.by_file) {
            if (auto path = now(file); path != file) {
                taken.insert(std::move(path));
            }
        }
    }
    for (auto& [dir, db] : compile_dbs_) {
        std::map<std::string, IncludeDirs, std::less<>> moved;
        for (auto& [file, dirs] : db.by_file) {
            auto path = now(file);
            // One of a file that is gone may be there, in this database or in another one.
            if (path != file || !taken.contains(path)) {
                moved.insert_or_assign(std::move(path), std::move(dirs));
            }
        }
        db.by_file = std::move(moved);
    }
}

const IncludeDirs* ProjectConfig::own_include_dirs(std::string_view file) const {
    for (const auto& [dir, db] : compile_dbs_) {
        if (const auto own = db.by_file.find(file); own != db.by_file.end()) {
            return &own->second;
        }
    }
    return nullptr;
}

const std::vector<std::string>& ProjectConfig::include_dirs_for(std::string_view file,
                                                                bool angled) const {
    const auto* own = own_include_dirs(file);
    const auto& dirs = own != nullptr ? *own : all_include_dirs_;
    return angled && dirs.angled ? *dirs.angled : dirs.all;
}

bool ProjectConfig::lacks_include_dirs(std::string_view file) const {
    return std::ranges::all_of(include_dirs_for(file), is_outside);
}

} // namespace ulsp::analysis::resolve
