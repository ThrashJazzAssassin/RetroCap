#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

struct _XDisplay;

namespace retrocap {

enum class DragUiState : uint8_t {
    Idle = 0,
    Exporting = 1,
    Dropped = 2,
    Saved = 3,
    Empty = 4
};

enum class FileDragOutcome : int {
    Failed = 0,
    Cancelled = 1,
    Dropped = 2
};

inline std::string formatFileUriList(const std::vector<std::string>& utf8Paths) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const std::string& rawPath : utf8Paths) {
        if (rawPath.empty()) {
            continue;
        }
        std::string norm = rawPath;
        for (char& c : norm) {
            if (c == '\\') {
                c = '/';
            }
        }
        out.append("file://");
        if (norm.front() != '/') {
            // Windows drive path (e.g. C:/...) -> file:///C:/...
            out.push_back('/');
        }
        for (char ch : norm) {
            const unsigned char c = static_cast<unsigned char>(ch);
            const bool unreserved =
                (c >= 'A' && c <= 'Z') ||
                (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') ||
                c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':';
            if (unreserved) {
                out.push_back(ch);
            } else {
                out.push_back('%');
                out.push_back(kHex[(c >> 4) & 0x0Fu]);
                out.push_back(kHex[c & 0x0Fu]);
            }
        }
        out.append("\r\n");
    }
    return out;
}

#if defined(_WIN32)
FileDragOutcome startOsFileDragWin32(const std::vector<std::string>& utf8FilePaths) noexcept;
#elif defined(__linux__)
FileDragOutcome startOsFileDragX11(_XDisplay* display,
                                   unsigned long sourceWindow,
                                   const std::vector<std::string>& utf8FilePaths) noexcept;
#endif

} // namespace retrocap
