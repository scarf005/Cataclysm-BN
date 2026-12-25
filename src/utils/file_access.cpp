#include "utils/file_access.h"

#if defined(_WIN32)
#    include "catacharset.h"
#    include "platform_win.h"
#endif

#if defined(_WIN32)
auto long_path(const std::string& path) -> std::string {
    const auto wide = utf8_to_wstr(path);
    // The size counts the zero at the end.
    const auto size = GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr);
    // A new folder may have 247 units at most.
    if (size <= 248) { return path; }
    auto full = std::wstring(size, L'\0');
    full.resize(GetFullPathNameW(wide.c_str(), size, full.data(), nullptr));
    if (full.starts_with(L"\\\\?\\") || full.starts_with(L"\\\\.\\")) { return wstr_to_utf8(full); }
    if (full.starts_with(L"\\\\")) { return wstr_to_utf8(L"\\\\?\\UNC\\" + full.substr(2)); }
    return wstr_to_utf8(L"\\\\?\\" + full);
}
#else
auto long_path(const std::string& path) -> std::string { return path; }
#endif
