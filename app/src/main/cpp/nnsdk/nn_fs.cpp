#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include <android/log.h>

#include "nnsdk_export.hpp"

namespace octopath0::nn::fs {

using Result = uint32_t;

constexpr Result kResultSuccess      = 0x0u;
constexpr Result kResultPathNotFound = 0x202u;
constexpr Result kResultInvalidArg   = 0xE001u;
constexpr Result kResultIoError      = 0xE002u;

constexpr uint32_t kOpenModeRead   = 1u << 0;
constexpr uint32_t kOpenModeWrite  = 1u << 1;
constexpr uint32_t kOpenModeAppend = 1u << 2;

enum class DirectoryEntryType : uint8_t {
    Directory = 0,
    File      = 1,
};

struct FileHandle {
    uint64_t id = 0;
};

struct DirectoryHandle {
    uint64_t id = 0;
};

struct DirectoryEntry {
    char               name[768]{};
    DirectoryEntryType type = DirectoryEntryType::File;
    int64_t            file_size = 0;
};

struct UeArchiveInfo {
    std::string virtual_path;
    std::string host_path;
    std::string extension; // ".pak", ".utoc", ".ucas"
    int64_t     size_bytes = 0;
};

namespace {

constexpr const char* kLogTag = "Octopath0NNFS";

struct OpenFileRecord {
    int         fd        = -1;
    uint32_t    open_mode = 0u;
    std::string host_path;
};

struct OpenDirRecord {
    DIR*        dir = nullptr;
    std::string host_path;
};

std::mutex                                    g_fs_mutex;
std::unordered_map<std::string, std::string>  g_mounts;
std::unordered_map<uint64_t, OpenFileRecord>  g_open_files;
std::unordered_map<uint64_t, OpenDirRecord>   g_open_dirs;
uint64_t                                      g_next_handle = 1u;

std::string trim_whitespace(std::string s) {
    auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    // Hapus tanda kutip ganda jika ada
    if (s.size() >= 2u && s.front() == '"' && s.back() == '"') {
        s = s.substr(1u, s.size() - 2u);
    }
    return s;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool directory_exists(const std::string& path) noexcept {
    struct stat st{};
    return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
}

bool resolve_virtual_path_locked(const char* virtual_path, std::string& out_host_path) {
    if (virtual_path == nullptr || virtual_path[0] == '\0') {
        return false;
    }

    const std::string vp(virtual_path);
    const size_t colon_pos = vp.find(':');
    if (colon_pos == std::string::npos) {
        // Jika bukan path dengan mount prefix, anggap langsung host path
        out_host_path = vp;
        return true;
    }

    const std::string mount_name = vp.substr(0u, colon_pos);
    std::string rel = vp.substr(colon_pos + 1u);
    while (!rel.empty() && (rel.front() == '/' || rel.front() == '\\')) {
        rel.erase(rel.begin());
    }
    for (char& c : rel) {
        if (c == '\\') {
            c = '/';
        }
    }

    // Tolak traversal keluar root mount
    if (rel.find("..") != std::string::npos) {
        return false;
    }

    auto it = g_mounts.find(mount_name);
    if (it == g_mounts.end()) {
        return false;
    }

    if (rel.empty()) {
        out_host_path = it->second;
    } else {
        out_host_path = it->second + "/" + rel;
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Mount & Konfigurasi rutas.txt
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API Result MountRom(const char* mount_name, const char* romfs_dir) {
    if (mount_name == nullptr || romfs_dir == nullptr || romfs_dir[0] == '\0') {
        return kResultInvalidArg;
    }
    const std::string dir(romfs_dir);
    if (!directory_exists(dir)) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "MountRom '%s': direktori '%s' tidak ditemukan.",
                            mount_name, dir.c_str());
        return kResultPathNotFound;
    }

    std::lock_guard<std::mutex> lock(g_fs_mutex);
    g_mounts[mount_name] = dir;
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "MountRom '%s:' -> '%s'",
                        mount_name, dir.c_str());
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result MountExeFs(const char* mount_name, const char* exefs_dir) {
    if (mount_name == nullptr || exefs_dir == nullptr || exefs_dir[0] == '\0') {
        return kResultInvalidArg;
    }
    const std::string dir(exefs_dir);
    if (!directory_exists(dir)) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "MountExeFs '%s': direktori '%s' tidak ditemukan.",
                            mount_name, dir.c_str());
        return kResultPathNotFound;
    }

    std::lock_guard<std::mutex> lock(g_fs_mutex);
    g_mounts[mount_name] = dir;
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "MountExeFs '%s:' -> '%s'",
                        mount_name, dir.c_str());
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API void Unmount(const char* mount_name) {
    if (mount_name == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_fs_mutex);
    g_mounts.erase(mount_name);
}

/**
 * Membaca rutas.txt lalu me-mount direktori romfs dan exefs.
 * Format yang didukung:
 *   romfs=/sdcard/Octopath0/dump/romfs
 *   exefs=/sdcard/Octopath0/dump/exefs
 * atau 1 baris berisi folder root dump yang memuat subdirektori romfs/ dan exefs/.
 */
OCTOPATH0_NNSDK_API Result MountFromRutasFile(const char* rutas_txt_path) {
    if (rutas_txt_path == nullptr || rutas_txt_path[0] == '\0') {
        return kResultInvalidArg;
    }

    std::ifstream ifs(rutas_txt_path);
    if (!ifs.is_open()) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "Gagal membuka rutas.txt: '%s'", rutas_txt_path);
        return kResultPathNotFound;
    }

    std::string romfs_path;
    std::string exefs_path;
    std::string root_fallback;

    std::string line;
    while (std::getline(ifs, line)) {
        line = trim_whitespace(std::move(line));
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }

        const size_t eq = line.find('=');
        if (eq != std::string::npos) {
            const std::string key = to_lower_ascii(trim_whitespace(line.substr(0u, eq)));
            const std::string val = trim_whitespace(line.substr(eq + 1u));
            if (key == "romfs" || key == "romfs_path") {
                romfs_path = val;
            } else if (key == "exefs" || key == "exefs_path") {
                exefs_path = val;
            } else if (key == "root" || key == "dump" || key == "game_dir") {
                root_fallback = val;
            }
        } else if (root_fallback.empty()) {
            root_fallback = line;
        }
    }

    if (romfs_path.empty() && !root_fallback.empty()) {
        const std::string candidate = root_fallback + "/romfs";
        if (directory_exists(candidate)) {
            romfs_path = candidate;
        } else if (directory_exists(root_fallback)) {
            romfs_path = root_fallback;
        }
    }
    if (exefs_path.empty() && !root_fallback.empty()) {
        const std::string candidate = root_fallback + "/exefs";
        if (directory_exists(candidate)) {
            exefs_path = candidate;
        }
    }

    bool mounted_any = false;
    if (!romfs_path.empty() && MountRom("rom", romfs_path.c_str()) == kResultSuccess) {
        mounted_any = true;
    }
    if (!exefs_path.empty() && MountExeFs("exefs", exefs_path.c_str()) == kResultSuccess) {
        mounted_any = true;
    }

    if (!mounted_any) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "rutas.txt tidak memuat path romfs/exefs yang valid.");
        return kResultPathNotFound;
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "MountFromRutasFile selesai: romfs='%s', exefs='%s'",
                        romfs_path.c_str(), exefs_path.c_str());
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API std::string GetMountPath(const char* mount_name) {
    if (mount_name == nullptr) {
        return {};
    }
    std::lock_guard<std::mutex> lock(g_fs_mutex);
    auto it = g_mounts.find(mount_name);
    return (it != g_mounts.end()) ? it->second : std::string{};
}

// ---------------------------------------------------------------------------
// Operasi File & Direktori (mendukung arsip UE 5.4.2 .pak, .utoc, .ucas)
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API Result OpenFile(FileHandle* out_handle, const char* path, int32_t open_mode) {
    if (out_handle == nullptr || path == nullptr) {
        return kResultInvalidArg;
    }

    std::string host_path;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        if (!resolve_virtual_path_locked(path, host_path)) {
            return kResultPathNotFound;
        }
    }

    int flags = O_CLOEXEC;
    const bool want_r = (static_cast<uint32_t>(open_mode) & kOpenModeRead) != 0u;
    const bool want_w = (static_cast<uint32_t>(open_mode) & kOpenModeWrite) != 0u;
    if (want_r && want_w) {
        flags |= O_RDWR;
    } else if (want_w) {
        flags |= O_WRONLY;
    } else {
        flags |= O_RDONLY;
    }
    if ((static_cast<uint32_t>(open_mode) & kOpenModeAppend) != 0u) {
        flags |= O_APPEND;
    }

    const int fd = open(host_path.c_str(), flags);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "OpenFile gagal '%s' -> '%s'",
                            path, host_path.c_str());
        return kResultPathNotFound;
    }

    std::lock_guard<std::mutex> lock(g_fs_mutex);
    const uint64_t id = g_next_handle++;
    g_open_files[id] = {fd, static_cast<uint32_t>(open_mode), std::move(host_path)};
    out_handle->id = id;
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API void CloseFile(FileHandle handle) {
    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        auto it = g_open_files.find(handle.id);
        if (it == g_open_files.end()) {
            return;
        }
        fd = it->second.fd;
        g_open_files.erase(it);
    }
    if (fd >= 0) {
        close(fd);
    }
}

OCTOPATH0_NNSDK_API Result GetFileSize(int64_t* out_size, FileHandle handle) {
    if (out_size == nullptr) {
        return kResultInvalidArg;
    }
    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        auto it = g_open_files.find(handle.id);
        if (it == g_open_files.end()) {
            return kResultInvalidArg;
        }
        fd = it->second.fd;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0) {
        return kResultIoError;
    }
    *out_size = static_cast<int64_t>(st.st_size);
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result ReadFile(
    size_t*    out_bytes_read,
    FileHandle handle,
    int64_t    offset,
    void*      buffer,
    size_t     size
) {
    if (buffer == nullptr || offset < 0) {
        return kResultInvalidArg;
    }
    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        auto it = g_open_files.find(handle.id);
        if (it == g_open_files.end()) {
            return kResultInvalidArg;
        }
        fd = it->second.fd;
    }

    size_t total = 0u;
    auto* dst = static_cast<uint8_t*>(buffer);
    while (total < size) {
        const ssize_t n = pread(fd, dst + total, size - total, static_cast<off_t>(offset + total));
        if (n < 0) {
            if (out_bytes_read != nullptr) {
                *out_bytes_read = total;
            }
            return kResultIoError;
        }
        if (n == 0) {
            break;
        }
        total += static_cast<size_t>(n);
    }

    if (out_bytes_read != nullptr) {
        *out_bytes_read = total;
    }
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result GetEntryType(DirectoryEntryType* out_type, const char* path) {
    if (out_type == nullptr || path == nullptr) {
        return kResultInvalidArg;
    }
    std::string host_path;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        if (!resolve_virtual_path_locked(path, host_path)) {
            return kResultPathNotFound;
        }
    }
    struct stat st{};
    if (stat(host_path.c_str(), &st) != 0) {
        return kResultPathNotFound;
    }
    *out_type = S_ISDIR(st.st_mode) ? DirectoryEntryType::Directory : DirectoryEntryType::File;
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result OpenDirectory(DirectoryHandle* out_handle, const char* path, int32_t /*open_mode*/) {
    if (out_handle == nullptr || path == nullptr) {
        return kResultInvalidArg;
    }
    std::string host_path;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        if (!resolve_virtual_path_locked(path, host_path)) {
            return kResultPathNotFound;
        }
    }
    DIR* dir = opendir(host_path.c_str());
    if (dir == nullptr) {
        return kResultPathNotFound;
    }
    std::lock_guard<std::mutex> lock(g_fs_mutex);
    const uint64_t id = g_next_handle++;
    g_open_dirs[id] = {dir, std::move(host_path)};
    out_handle->id = id;
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result ReadDirectory(
    int64_t*        out_entry_count,
    DirectoryEntry* entry_buffer,
    DirectoryHandle handle,
    int64_t         entry_buffer_count
) {
    if (out_entry_count == nullptr || entry_buffer == nullptr || entry_buffer_count <= 0) {
        return kResultInvalidArg;
    }
    DIR* dir = nullptr;
    std::string base_path;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        auto it = g_open_dirs.find(handle.id);
        if (it == g_open_dirs.end()) {
            return kResultInvalidArg;
        }
        dir       = it->second.dir;
        base_path = it->second.host_path;
    }

    int64_t count = 0;
    while (count < entry_buffer_count) {
        struct dirent* ent = readdir(dir);
        if (ent == nullptr) {
            break;
        }
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        DirectoryEntry& out = entry_buffer[count];
        std::memset(&out, 0, sizeof(out));
        std::strncpy(out.name, ent->d_name, sizeof(out.name) - 1u);

        const std::string full = base_path + "/" + ent->d_name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0) {
            out.type = S_ISDIR(st.st_mode) ? DirectoryEntryType::Directory : DirectoryEntryType::File;
            out.file_size = S_ISREG(st.st_mode) ? static_cast<int64_t>(st.st_size) : 0;
        }
        ++count;
    }

    *out_entry_count = count;
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API void CloseDirectory(DirectoryHandle handle) {
    DIR* dir = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_fs_mutex);
        auto it = g_open_dirs.find(handle.id);
        if (it == g_open_dirs.end()) {
            return;
        }
        dir = it->second.dir;
        g_open_dirs.erase(it);
    }
    if (dir != nullptr) {
        closedir(dir);
    }
}

/**
 * Memindai dan mengembalikan daftar seluruh arsip UE 5.4.2 (.pak, .utoc, .ucas)
 * yang berada di bawah mount 'rom:'.
 */
OCTOPATH0_NNSDK_API std::vector<UeArchiveInfo> ListUnrealArchives(const char* mount_name) {
    std::vector<UeArchiveInfo> result;
    const std::string root = GetMountPath((mount_name != nullptr) ? mount_name : "rom");
    if (root.empty()) {
        return result;
    }

    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec) {
            break;
        }
        std::error_code fec;
        if (!entry.is_regular_file(fec) || fec) {
            continue;
        }
        const std::string ext = to_lower_ascii(entry.path().extension().string());
        if (ext != ".pak" && ext != ".utoc" && ext != ".ucas") {
            continue;
        }
        const std::string host = entry.path().string();
        std::string rel = host;
        if (host.rfind(root, 0) == 0 && host.size() > root.size()) {
            rel = host.substr(root.size());
            if (!rel.empty() && rel.front() == '/') {
                rel.erase(rel.begin());
            }
        }
        const std::string mname = (mount_name != nullptr) ? mount_name : "rom";
        UeArchiveInfo info{};
        info.virtual_path = mname + ":/" + rel;
        info.host_path    = host;
        info.extension    = ext;
        info.size_bytes   = static_cast<int64_t>(entry.file_size(fec));
        result.push_back(std::move(info));
    }

    std::sort(result.begin(), result.end(), [](const UeArchiveInfo& a, const UeArchiveInfo& b) {
        return a.virtual_path < b.virtual_path;
    });
    return result;
}

/**
 * Membaca rentang byte dari arsip .pak / .utoc / .ucas berdasarkan path virtual.
 */
OCTOPATH0_NNSDK_API Result ReadArchiveSlice(
    const char* virtual_path,
    int64_t     offset,
    void*       dst_buffer,
    size_t      size,
    size_t*     out_bytes_read
) {
    FileHandle fh{};
    Result res = OpenFile(&fh, virtual_path, static_cast<int32_t>(kOpenModeRead));
    if (res != kResultSuccess) {
        return res;
    }
    res = ReadFile(out_bytes_read, fh, offset, dst_buffer, size);
    CloseFile(fh);
    return res;
}

} // namespace octopath0::nn::fs
