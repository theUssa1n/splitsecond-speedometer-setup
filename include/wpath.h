// ---------------------------------------------------------
// UTF-8 PATH HELPERS
//
// All paths inside the setup tool are UTF-8 std::string. Every file-system
// call goes through the wide (W) API via these helpers, so folders with
// non-ASCII names (any language) work regardless of the ANSI code page.
// ---------------------------------------------------------
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace wpath {

inline std::wstring Widen(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (size <= 1) return std::wstring();
    std::wstring out(static_cast<std::size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &out[0], size);
    return out;
}

inline std::string Narrow(const std::wstring& wide) {
    if (wide.empty()) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return std::string();
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &out[0], size, nullptr, nullptr);
    return out;
}

inline DWORD Attrs(const std::string& path) {
    return GetFileAttributesW(Widen(path).c_str());
}

inline bool IsDir(const std::string& path) {
    const DWORD a = Attrs(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

inline bool IsFile(const std::string& path) {
    const DWORD a = Attrs(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline bool Exists(const std::string& path) {
    return Attrs(path) != INVALID_FILE_ATTRIBUTES;
}

struct DirEntry {
    std::string name;  // UTF-8, no path
    bool isDir = false;
};

// Lists `dir` entries matching `pattern` ("*" or "*.params"); "." and ".." are
// skipped. Returns false when the folder cannot be enumerated.
inline bool ListDir(const std::string& dir, const char* pattern, std::vector<DirEntry>& out) {
    out.clear();
    WIN32_FIND_DATAW fd;
    const std::wstring spec = Widen(dir) + L"\\" + Widen(pattern);
    HANDLE h = FindFirstFileW(spec.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (fd.cFileName[0] == L'.' &&
            (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0)))
            continue;
        DirEntry e;
        e.name = Narrow(fd.cFileName);
        e.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.push_back(e);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

inline bool ReadAll(const std::string& path, std::vector<std::uint8_t>& out) {
    out.clear();
    HANDLE h = CreateFileW(Widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart >= 0 && size.QuadPart < (1LL << 30);
    if (ok) {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        std::size_t done = 0;
        while (ok && done < out.size()) {
            DWORD got = 0;
            const DWORD want = static_cast<DWORD>(out.size() - done > (1u << 24) ? (1u << 24) : out.size() - done);
            ok = ReadFile(h, out.data() + done, want, &got, nullptr) && got != 0;
            done += got;
        }
    }
    CloseHandle(h);
    if (!ok) out.clear();
    return ok;
}

// Writes `size` bytes to a temporary file next to `path`, checks every step, and
// swaps it over the target. A crash or a full disk never leaves a half-written
// target behind.
inline bool WriteAtomic(const std::string& path, const void* data, std::size_t size,
                        std::string& error) {
    const std::wstring target = Widen(path);
    const std::wstring temp = target + L".speedo-tmp";

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, temp.c_str(), L"wb") != 0 || !fp) {
        error = "cannot create a temporary file next to the target";
        return false;
    }
    bool ok = (size == 0) || (std::fwrite(data, 1, size, fp) == size);
    ok = (std::fflush(fp) == 0) && ok;
    ok = (std::fclose(fp) == 0) && ok;
    if (!ok) {
        DeleteFileW(temp.c_str());
        error = "cannot write the file (disk full?)";
        return false;
    }
    if (!MoveFileExW(temp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(temp.c_str());
        error = "cannot replace the target file (error " + std::to_string(code) +
                "; is it read-only or in use?)";
        return false;
    }
    return true;
}

inline bool CopyNoOverwrite(const std::string& from, const std::string& to) {
    return CopyFileW(Widen(from).c_str(), Widen(to).c_str(), TRUE) != 0;
}

}  // namespace wpath
