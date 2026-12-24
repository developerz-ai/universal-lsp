#include "index/files_ahead.hpp"

#if defined(__linux__)
#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace ulsp::indexer {

#if defined(__linux__)

FilesAhead::FilesAhead(const std::filesystem::path& root)
    : root_(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {}

bool FilesAhead::fetch(const std::string& path) const {
    if (!root_.valid()) {
        return false;
    }
    // O_NONBLOCK: a FIFO put in the file's place would hold the scan here for ever.
    const auto file =
        core::open_beneath(root_.get(), core::path_from_utf8(path), O_RDONLY | O_NONBLOCK);

    struct stat info {};

    return file.valid() && ::fstat(file.get(), &info) == 0 && S_ISREG(info.st_mode) &&
           ::posix_fadvise(file.get(), 0, 0, POSIX_FADV_WILLNEED) == 0;
}

#else

FilesAhead::FilesAhead(const std::filesystem::path& /*root*/) {}

bool FilesAhead::fetch(const std::string& /*path*/) const {
    return false;
}

#endif

} // namespace ulsp::indexer
