#include "engine/index/python_files.hpp"

namespace ulsp::indexer {

using analysis::extract::FileFacts;

const FileFacts* PythonFiles::facts(std::uint32_t file) {
    if (file == own_) {
        return &facts_;
    }
    const auto& extracted = snap_.files()[file]->extracted;
    if (extracted == nullptr) { // a config file
        return nullptr;
    }
    const FileFacts& said = extracted->surface();
    return said.language == "python" ? &said : nullptr;
}

std::string_view PythonFiles::path(std::uint32_t file) {
    return snap_.files()[file]->path;
}

std::optional<std::uint32_t> PythonFiles::at(std::string_view path) {
    return snap_.file_index(path);
}

} // namespace ulsp::indexer
