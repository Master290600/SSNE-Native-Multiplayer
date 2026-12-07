#pragma once

#include <filesystem>

namespace gc {

// Keep logical paths in metadata and add the Win32 namespace only where a
// filesystem operation needs it. The extended namespace requires absolute
// paths, backslashes, and no dot components.
inline std::filesystem::path native_path(std::filesystem::path path) {
#ifdef _WIN32
    if (path.empty()) return path;
    path.make_preferred();
    if (path.native().starts_with(LR"(\\?\)") || path.native().starts_with(LR"(\\.\)"))
        return path;
    const auto full = std::filesystem::absolute(path).lexically_normal().make_preferred();
    if (full.native().starts_with(LR"(\\)")) return LR"(\\?\UNC\)" + full.native().substr(2);
    return LR"(\\?\)" + full.native();
#else
    return path;
#endif
}

} // namespace gc
