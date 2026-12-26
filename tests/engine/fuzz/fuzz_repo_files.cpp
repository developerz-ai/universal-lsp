// libFuzzer: arbitrary bytes -> the readers of files a repository holds beside its
// sources: ulsp.toml, ulsp.lock, .gitattributes, package.json, tsconfig.json, go.mod,
// Cargo.toml, composer.json, compile_commands.json, *.csproj, the SCIP index and stack trace an
// agent hands over. The first byte says which; the rest is the file. A finding is a
// crash, a sanitizer report, a hang, or an exception that is no engine error.
#include "analysis/resolve/project_config.hpp"
#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/index/trace.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/defaults.hpp"
#include "index/protobuf.hpp"
#include "resolve/csharp_projects.hpp"
#include "resolve/go_modules.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

using namespace ulsp;

constexpr std::array<std::string_view, 10> build_files{
    "package.json",  "tsconfig.json",         "go.mod",         "Cargo.toml",     "composer.json",
    "jsconfig.json", "compile_commands.json", "p/package.json", "pyproject.toml", "go.work"};

/// A message, and a message in each of its byte fields, as SCIP nests them.
void read_messages(std::string_view bytes, int depth) {
    indexer::proto::Reader reader(bytes);
    indexer::proto::Field field;
    while (reader.next(field)) {
        if (field.wire == indexer::proto::Wire::bytes) {
            static_cast<void>(indexer::proto::Reader::int32s(field));
            if (depth > 0) {
                read_messages(field.bytes, depth - 1);
            }
        }
    }
}

void read_file(std::uint8_t which, std::string_view text) {
    switch (which % 7) {
    case 0:
        static_cast<void>(workspace::Config::parse(text, "ulsp.toml", "sub/", text));
        break;
    case 1:
        static_cast<void>(plugin::parse_lockfile(text, "ulsp.lock"));
        break;
    case 2: {
        analysis::resolve::ProjectConfig config("/ws");
        const auto name = build_files.at((which / 7U) % build_files.size());
        if (analysis::resolve::ProjectConfig::is_config(name)) {
            static_cast<void>(config.set(name, text));
            static_cast<void>(config.include_dirs_for("src/a.c"));
            config.remove(name);
        }
        analysis::resolve::GoModules modules;
        if (analysis::resolve::GoModules::is_config(name)) {
            static_cast<void>(modules.set(name, text));
            static_cast<void>(modules.package_dir("a/b.go", text.substr(0, text.find('\n'))));
            modules.remove(name);
        }
        break;
    }
    case 3:
        static_cast<void>(indexer::parse_trace(text));
        break;
    case 4:
        static_cast<void>(workspace::gitattributes_excludes(text));
        break;
    case 5: {
        analysis::resolve::CSharpProjects projects;
        static_cast<void>(projects.set("a/a.csproj", text));
        static_cast<void>(projects.set("Directory.Build.props", text));
        static_cast<void>(projects.member("a/a.csproj", "a/src/b.cs"));
        static_cast<void>(projects.scope("a/src/b.cs", "System", {}));
        static_cast<void>(projects.visible("a/src/b.cs", "c.cs", true));
        break;
    }
    default:
        read_messages(text, 4);
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    try {
        read_file(data[0], {reinterpret_cast<const char*>(data) + 1, size - 1});
    } catch (const core::Error& e) {
        if (core::has_control(e.what())) {
            std::abort(); // its message is a line of an answer
        }
    }
    return 0;
}
