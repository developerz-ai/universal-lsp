// Which directories a file of the JVM languages sees, and the source sets of Kotlin
// Multiplatform, by their names: a set is compiled with those it is built on, never with a
// sibling.
#include "analysis/resolve/jvm_source_roots.hpp"

#include "paths.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::uint32_t kJvm = 1U << 0U;
constexpr std::uint32_t kAndroid = 1U << 1U;
constexpr std::uint32_t kJs = 1U << 2U;
constexpr std::uint32_t kWasmJs = 1U << 3U;
constexpr std::uint32_t kWasmWasi = 1U << 4U;
constexpr std::uint32_t kLinux = 1U << 5U;
constexpr std::uint32_t kWindows = 1U << 6U;
constexpr std::uint32_t kMacos = 1U << 7U;
constexpr std::uint32_t kIos = 1U << 8U;
constexpr std::uint32_t kTvos = 1U << 9U;
constexpr std::uint32_t kWatchos = 1U << 10U;
constexpr std::uint32_t kAndroidNative = 1U << 11U;
constexpr std::uint32_t kEvery = (1U << 12U) - 1;
constexpr std::uint32_t kApple = kMacos | kIos | kTvos | kWatchos;
constexpr std::uint32_t kUnix = kApple | kLinux | kAndroidNative;

constexpr std::array kSets{
    std::pair{std::string_view{"common"}, kEvery},
    std::pair{std::string_view{"jvm"}, kJvm},
    std::pair{std::string_view{"android"}, kAndroid},
    std::pair{std::string_view{"js"}, kJs},
    std::pair{std::string_view{"wasmJs"}, kWasmJs},
    std::pair{std::string_view{"wasmWasi"}, kWasmWasi},
    std::pair{std::string_view{"wasm"}, kWasmJs | kWasmWasi},
    std::pair{std::string_view{"web"}, kJs | kWasmJs},
    std::pair{std::string_view{"native"}, kUnix | kWindows},
    std::pair{std::string_view{"posix"}, kUnix | kWindows},
    std::pair{std::string_view{"nix"}, kUnix},
    std::pair{std::string_view{"linux"}, kLinux},
    std::pair{std::string_view{"mingw"}, kWindows},
    std::pair{std::string_view{"windows"}, kWindows},
    std::pair{std::string_view{"apple"}, kApple},
    std::pair{std::string_view{"darwin"}, kApple},
    std::pair{std::string_view{"macos"}, kMacos},
    std::pair{std::string_view{"ios"}, kIos},
    std::pair{std::string_view{"tvos"}, kTvos},
    std::pair{std::string_view{"watchos"}, kWatchos},
    std::pair{std::string_view{"androidNative"}, kAndroidNative},
};

/// `X64`, `SimulatorArm64`, `32`: what follows a platform's name for one of its processors.
bool processor(std::string_view rest) {
    for (const std::string_view device : {"Simulator", "Device"}) {
        rest.remove_prefix(rest.starts_with(device) ? device.size() : 0);
    }
    for (const std::string_view kind : {"Arm", "X"}) {
        rest.remove_prefix(rest.starts_with(kind) ? kind.size() : 0);
    }
    return !rest.empty() && std::isdigit(static_cast<unsigned char>(rest.front())) != 0;
}

bool capital(std::string_view text) {
    return !text.empty() && std::isupper(static_cast<unsigned char>(text.front())) != 0;
}

/// The platforms of a source set by its name, and how many it names. None: not told.
struct Named {
    std::uint32_t platforms = 0;
    int parts = 0;
};

/// `jvm`, `iosArm64`, `jvmAndPosix`, `commonJvmAndroid` (what two of them share), `nonJvm`.
Named platforms_named(std::string_view name) {
    Named out;
    std::uint32_t all = 0; // `common` beside another says what the others share
    const bool others = name.starts_with("non") && capital(name.substr(3));
    name.remove_prefix(others ? 3 : 0);
    while (!name.empty()) {
        std::string rest(name);
        rest.front() = static_cast<char>(std::tolower(static_cast<unsigned char>(rest.front())));
        std::string_view longest; // `androidNative` before `android`
        std::uint32_t platforms = 0;
        for (const auto& [set, its] : kSets) {
            if (rest.starts_with(set) && set.size() > longest.size()) {
                longest = set;
                platforms = its;
            }
        }
        name.remove_prefix(longest.size());
        for (const std::string_view kind : {"Unit", "Host", "Instrumented", "Device"}) {
            name.remove_prefix(longest == "android" && name == kind ? kind.size() : 0);
        }
        if (processor(name)) {
            name.remove_prefix(std::min(name.find("And"), name.size()));
        }
        if (longest.empty() || (!name.empty() && !capital(name))) {
            return {};
        }
        name.remove_prefix(name.starts_with("And") && capital(name.substr(3)) ? 3 : 0);
        all |= platforms == kEvery ? 0 : platforms;
        ++out.parts;
    }
    out.platforms = all == 0 ? kEvery : all;
    out.platforms = others ? kEvery & ~out.platforms : out.platforms;
    return out;
}

/// Calls `f` with where each directory `src/` of `path` begins, the leftmost first, until it
/// says true.
template <class F>
void each_src(std::string_view path, const F& f) {
    for (auto at = path.find("src/"); at != std::string_view::npos;
         at = path.find("src/", at + 1)) {
        if ((at == 0 || path[at - 1] == '/') && f(at)) {
            return;
        }
    }
}

/// Of `core/src/main/java/shop/Runner.java` the module `core/` and the set `main`.
struct SourceSet {
    std::string_view module;
    std::string_view set;
};

std::optional<SourceSet> gradle_set(std::string_view path) {
    std::optional<SourceSet> out;
    each_src(path, [&](std::size_t at) {
        const auto rest = path.substr(at + 4);
        const auto end = rest.find('/');
        if (end == std::string_view::npos) {
            return true;
        }
        const auto directory = rest.substr(end + 1);
        if (directory.starts_with("java/") || directory.starts_with("kotlin/")) {
            out = {.module = path.substr(0, at), .set = rest.substr(0, end)};
        }
        return out.has_value();
    });
    return out;
}

/// Of `core/jvm/src/shop/A.kt` and `core/common/test/B.kt` the module `core/` and the platforms:
/// a directory for each set.
std::optional<std::pair<std::string_view, std::uint32_t>> flat_set(std::string_view path) {
    for (std::size_t from = 0; from < path.size();) {
        const auto end = path.find('/', from);
        if (end == std::string_view::npos) {
            break;
        }
        const auto rest = path.substr(end + 1);
        if (rest.starts_with("src/") || rest.starts_with("test/")) {
            if (const auto named = platforms_named(path.substr(from, end - from));
                named.platforms != 0) {
                return std::pair{path.substr(0, from), named.platforms};
            }
        }
        from = end + 1;
    }
    return std::nullopt;
}

} // namespace

std::uint32_t platforms_of(std::string_view path) {
    if (const auto gradle = gradle_set(path)) {
        auto set = gradle->set;
        const auto kind = set.ends_with("Main") || set.ends_with("Test") ? std::size_t{4} : 0;
        set.remove_suffix(kind);
        const auto named = platforms_named(set);
        // `src/commonJvmAndroid/kotlin`; `src/android/java` may be a set of any project's own.
        if (named.platforms == 0 || (kind == 0 && named.parts < 2)) {
            return 0;
        }
        const bool tests = gradle->set.ends_with("Test");
        const bool shared = named.parts > 1 && set.starts_with("common");
        return named.platforms | (tests ? kTestSet : shared ? kSharedSet : 0);
    }
    const auto flat = flat_set(path);
    return flat ? flat->second : 0;
}

bool other_module(std::string_view a, std::string_view b) {
    const auto module = [](std::string_view path) -> std::optional<std::string_view> {
        if (const auto gradle = gradle_set(path)) {
            return gradle->module;
        }
        const auto flat = flat_set(path);
        return flat ? std::optional(flat->first) : std::nullopt;
    };
    const auto one = module(a);
    const auto other = module(b);
    return one && other && *one != *other;
}

bool compiled_with(std::string_view module, bool tests, std::string_view path) {
    const auto there = gradle_set(path);
    return there && there->module == module && platforms_of(path) != 0 &&
           (tests || !there->set.ends_with("Test"));
}

std::string_view jvm_module(std::string_view path) {
    const auto gradle = gradle_set(path);
    return gradle ? gradle->module : std::string_view{};
}

// The JVM source roots `importer` sees. In a Gradle/Maven source set
// (`<p>/src/<set>/<kotlin|java>/...`, the leftmost such run of segments): the
// roots of each language of the family in its set and in `main`, since a package
// spans main and test and Kotlin and Java; nothing above `<p>`, which is another
// tree (`all` = true: every root counts). Elsewhere: the importer's ancestors,
// nearest first (`all` = false: the nearest root holding the name wins).
JvmSourceRoots jvm_source_roots(std::string_view importer, std::string_view language,
                                const parse::LanguageRegistry& languages) {
    const auto family = languages.family(language);
    for (auto at = importer.find("src/"); at != std::string_view::npos;
         at = importer.find("src/", at + 1)) {
        if (at != 0 && importer[at - 1] != '/') {
            continue;
        }
        const auto set_end = importer.find('/', at + 4);
        const auto lang_end =
            set_end == std::string_view::npos ? set_end : importer.find('/', set_end + 1);
        if (lang_end == std::string_view::npos) {
            break;
        }
        const auto lang = importer.substr(set_end + 1, lang_end - set_end - 1);
        if (languages.find(lang) == nullptr || languages.family(lang) != family) {
            continue;
        }
        const std::string project(importer.substr(0, at));
        const auto set = importer.substr(at + 4, set_end - at - 4);
        JvmSourceRoots out{.dirs = {},
                           .all = true,
                           .platforms = platforms_of(importer),
                           .open = language == "scala",
                           .module = project,
                           .tests = set.ends_with("Test")};
        // Kotlin Multiplatform's `jvmTest` sees `jvmMain`, `commonTest` and `commonMain`.
        const std::string target(set.substr(0, set.size() - (set.ends_with("Test") ? 4 : 0)));
        std::vector<std::string> sets{std::string(set), "main"};
        if (set.ends_with("Test")) {
            sets.insert(sets.end(), {target + "Main", "commonTest", "commonMain"});
        } else if (set.ends_with("Main")) {
            sets.emplace_back("commonMain");
        }
        for (const auto& s : sets) {
            for (const auto& each : languages.languages()) {
                if (each->family() != family) {
                    continue;
                }
                auto dir = project;
                dir.append("src/").append(s).append("/").append(each->id());
                if (std::ranges::find(out.dirs, dir) == out.dirs.end()) {
                    out.dirs.push_back(std::move(dir));
                }
            }
        }
        return out;
    }
    JvmSourceRoots out{.dirs = {},
                       .all = false,
                       .platforms = platforms_of(importer),
                       .open = false,
                       .module = {},
                       .tests = false};
    for (std::string_view dir = paths::dirname(importer);; dir = paths::dirname(dir)) {
        out.dirs.emplace_back(dir);
        if (dir.empty()) {
            return out;
        }
    }
}

} // namespace ulsp::analysis::resolve
