// Tier 3's resolution gain on a real tree, read-only: every listed file is
// extracted and resolved twice (with and without the type engine's columns)
// and the certain edges compared. Not a ctest: it reads a checkout outside
// the repository. Run from an optimised build:
//   git -C <repo> ls-files '*.ts' '*.tsx' '*tsconfig*.json' '*package.json' > list
//   build/release/tests/analysis/analysis_types_precision <repo> list
#include "precision.hpp"

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: analysis_types_precision <root> <file-list>\n";
        return 2;
    }
    const std::filesystem::path root(argv[1]);
    std::ifstream list(argv[2]);
    if (!list) {
        std::cerr << "cannot read the file list " << argv[2] << '\n';
        return 2;
    }
    std::map<std::string, std::string> files;
    for (std::string line; std::getline(list, line);) {
        if (line.empty() || line.find("node_modules/") != std::string::npos) {
            continue;
        }
        std::ifstream in(root / line, std::ios::binary);
        if (!in) {
            continue; // listed but deleted in the working tree
        }
        std::ostringstream text;
        text << in.rdbuf();
        files.emplace(line, text.str());
    }
    std::cout << files.size() << " files\n";
    const auto p = ulsp::analysis::test::measure(files, root.string());
    std::cout << p.report() << "\ntyped receivers " << p.typed_receivers << '\n';
    for (const auto& s : p.samples) {
        std::cout << "  " << s << '\n';
    }
    return 0;
}
