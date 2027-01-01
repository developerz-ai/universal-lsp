// Which settings of a Python project say that its modules are found in src/.
#include "../core/spit.hpp"
#include "../core/temp_dir.hpp"
#include "edit/python_roots.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using Files = std::vector<std::pair<std::string, std::string>>; // a name, and the text of it

bool is_searched(const std::string& name, const std::string& text) {
    const ulsp::test::TempDir dir;
    ulsp::test::spit(dir.path() / name, text);
    return ulsp::edit::detail::searches_src(dir.path());
}

TEST(EnginePythonRoots, ASettingHasSrcSearched) {
    const Files files{
        {"pyproject.toml", "[tool.setuptools.packages.find]\nwhere = [\"src\"]\n"},
        {"pyproject.toml",
         "[tool.setuptools.packages.find]\nwhere = [\n  \"lib\", # ours\n  'src/',\n]\n"},
        {"pyproject.toml", "[tool.setuptools]\r\npackage-dir = {\"\" = \"src\"}\r\n"},
        {"pyproject.toml", "[tool.setuptools.package-dir]\n\"\" = \"src\"\n"},
        {"pyproject.toml", "[tool.pdm.build]\npackage-dir = \"src\"\n"},
        {"pyproject.toml", "[tool.poetry]\npackages = [{ include = \"app\", from = \"src\" }]\n"},
        {"pyproject.toml", "[tool.hatch.build.targets.wheel]\npackages = [\"src/app\"]\n"},
        {"pyproject.toml", "[tool.hatch.build.targets.wheel]\nsources = [\"src\"]\n"},
        {"pyproject.toml", "[tool.uv.build-backend]\nmodule-root = \"src\"\n"},
        {"pyproject.toml", "[tool.maturin]\npython-source = \"./src\"\n"},
        {"pyproject.toml", "[tool.pytest.ini_options]\npythonpath = \". src\"\n"},
        {"setup.cfg", "[options]\npackage_dir =\n    = src\n"},
        {"setup.cfg", "[options.packages.find]\nwhere = src\n"},
        {"setup.py",
         "setup(\n    package_dir={\"\": \"src\"},\n    packages=find_packages(\"src\"),\n)\n"},
        {"setup.py", "setup(packages=find_namespace_packages('src'))\n"},
        {"setup.py", "setup(packages=find_packages(exclude=[\"a\"], where=\"src\"))\n"},
        {"pytest.ini", "[pytest]\npythonpath =\n    lib\n    src\n"},
        {"tox.ini", "[testenv]\nsetenv =\n    PYTHONPATH = {toxinidir}/src\n"},
    };
    for (const auto& [name, text] : files) {
        EXPECT_TRUE(is_searched(name, text)) << name << "\n" << text;
    }
}

TEST(EnginePythonRoots, TheWordAloneDoesNot) {
    const Files files{
        {"pyproject.toml", "# src\n"},
        {"pyproject.toml", "[tool.setuptools.packages.find]\nwhere = [\"lib\"] # not src\n"},
        {"pyproject.toml",
         "[tool.setuptools.packages.find]\n# where = [\"src\"]\nwhere = [\".\"]\n"},
        {"pyproject.toml", "[project]\ndescription = \"what is in src\"\n"},
        {"pyproject.toml", "[tool.coverage.run]\nsource = [\"src\"]\n"},
        {"pyproject.toml",
         "[tool.setuptools.packages.find]\nwhere = [\"lib\"]\nexclude = [\"src\"]\n"},
        {"pyproject.toml", "[tool.setuptools.package-dir]\napp = \"src\"\n"},
        {"pyproject.toml", "[tool.setuptools]\npackages = [\"src\"]\n"},
        {"pyproject.toml",
         "[tool.setuptools.packages.find]\nwhere = [\"src/app\", \"lib/src\", \"srcs\"]\n"},
        {"setup.cfg", "[options.packages.find]\n; where = src\nwhere = lib\n"},
        {"setup.py", "from src import version\nsetup(package_dir={\"app\": \"src\"})\n"},
        {"pytest.ini", "[pytest]\npythonpath = lib\n    testpaths = src\n"},
        {"README.md", "where = src\n"},
    };
    for (const auto& [name, text] : files) {
        EXPECT_FALSE(is_searched(name, text)) << name << "\n" << text;
    }
}

} // namespace
