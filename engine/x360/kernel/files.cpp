// SPDX-License-Identifier: MIT
// Files. A device name ("D:", "rmcsave:") stands for a folder of the Mac. Reads and writes are done at once, on the
// thread that asks; for handles opened for asynchronous work the caller is told "pending" and finds the finished
// result in its status block, its event, its completion port or a completion routine.
#include "binding.h"
#include <algorithm>
#include <dirent.h>
#include <fcntl.h>
#include <optional>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>

using namespace kernel;

namespace
{
// ---- devices and names -----------------------------------------------------------------------------------------------------------
constexpr const char *UNFINISHED = ".new~";                      // the new contents of a file until its handle is closed

struct Mount
{
    std::string name, host;
    bool read_only;
    std::unordered_map<std::string, std::string> index;          // read-only devices: lower-case path -> host path
};
std::mutex mounts_lock;
std::vector<std::shared_ptr<Mount>> mounts;

std::string lower(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}
bool ends_with(const std::string &s, const char *end) { return s.size() >= strlen(end) && !s.compare(s.size() - strlen(end), std::string::npos, end); }

std::vector<std::string> list_directory(const std::string &host)
{
    std::vector<std::string> names;
    if (DIR *dir = opendir(host.c_str()))
    {
        while (const dirent *entry = readdir(dir))
        {
            const std::string name = entry->d_name;
            if (name[0] != '.' && !ends_with(name, UNFINISHED)) names.push_back(name);
        }
        closedir(dir);
    }
    std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    return names;
}

void add_to_index(Mount &mount, const std::string &guest_dir, const std::string &host_dir)
{
    for (const std::string &name : list_directory(host_dir))
    {
        const std::string key = guest_dir + "\\" + lower(name), host = host_dir + "/" + name;
        mount.index[key] = host;
        struct stat st;
        if (!stat(host.c_str(), &st) && S_ISDIR(st.st_mode)) add_to_index(mount, key, host);
    }
}

struct Location
{
    std::shared_ptr<Mount> mount;
    std::vector<std::string> parts;
};

std::optional<Location> locate(const std::string &guest_path)
{
    std::string path;                                            // one kind of separator, none doubled
    for (char c : guest_path)
    {
        if (c == '/') c = '\\';
        if (c != '\\' || path.size() < 1 || path.back() != '\\') path += c;
    }
    if (path.starts_with("\\??\\")) path.erase(0, 4);
    const std::string key = lower(path);
    Location found;
    size_t skip = 0;
    {
        std::lock_guard guard(mounts_lock);
        for (const auto &mount : mounts)
            if (key.starts_with(mount->name) && (key.size() == mount->name.size() || key[mount->name.size()] == '\\' || mount->name.back() == ':') &&
                mount->name.size() > skip)
            {
                found.mount = mount;
                skip = mount->name.size();
            }
    }
    if (!found.mount) return {};
    for (size_t at = skip; at < path.size(); )
    {
        const size_t end = std::min(path.find('\\', at), path.size());
        const std::string part = path.substr(at, end - at);
        if (part == "..") { if (!found.parts.empty()) found.parts.pop_back(); }
        else if (!part.empty() && part != ".") found.parts.push_back(part);
        at = end + 1;
    }
    return found;
}

struct Found
{
    std::string host;                                            // also for a new file: where it goes
    bool exists = false, parent_exists = false;
    struct stat st = {};
    bool directory() const { return S_ISDIR(st.st_mode); }
};

Found find(const Location &where)
{
    Found found;
    found.host = where.mount->host;
    found.parent_exists = true;
    if (where.mount->read_only)
    {
        std::string key;
        for (size_t i = 0; i < where.parts.size(); i++)
        {
            key += "\\" + lower(where.parts[i]);
            auto it = where.mount->index.find(key);
            if (it == where.mount->index.end()) { found.parent_exists = i + 1 == where.parts.size(); return found; }
            found.host = it->second;
        }
    }
    else
        for (size_t i = 0; i < where.parts.size(); i++)
        {
            const std::string &part = where.parts[i];
            const std::string exact = found.host + "/" + part;
            struct stat st;
            if (!lstat(exact.c_str(), &st)) { found.host = exact; continue; }
            const std::vector<std::string> names = list_directory(found.host);
            auto it = std::find_if(names.begin(), names.end(), [&](const std::string &n) { return !strcasecmp(n.c_str(), part.c_str()); });
            if (it == names.end()) { found.parent_exists = i + 1 == where.parts.size(); found.host = exact; return found; }
            found.host += "/" + *it;
        }
    found.exists = !stat(found.host.c_str(), &found.st);
    return found;
}

// ---- open files ---------------------------------------------------------------------------------------------------------------------
struct File : Object
{
    static constexpr Kind KIND = Kind::File;
    std::string guest_path, host;
    int fd = -1;
    bool directory = false, synchronous = false, readable = false, writable = false;
    bool unfinished = false, written = false, delete_on_close = false;
    std::mutex position_lock;
    uint64_t position = 0;
    std::vector<std::string> listing;                            // NtQueryDirectoryFile
    size_t listed = 0;
    bool listing_made = false;
    Ref<IoPort> port;
    uint32_t port_key = 0;

    File() : Object(KIND, Dispatcher::ManualEvent, 1) {}          // I/O is always finished: always signalled
    ~File() override;
};

File::~File()
{
    if (fd >= 0)
    {
        if (written) fsync(fd);
        close(fd);
    }
    if (unfinished && !delete_on_close && rename((host + UNFINISHED).c_str(), host.c_str()))
        x360_log("files", "%s cannot be replaced: %s", host.c_str(), strerror(errno));
    if (delete_on_close)
    {
        if (unfinished) unlink((host + UNFINISHED).c_str());
        if (directory) rmdir(host.c_str());
        else unlink(host.c_str());
    }
}

uint32_t status_from_errno(int error)
{
    switch (error)
    {
    case ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
    case ENOTDIR: return STATUS_OBJECT_PATH_NOT_FOUND;
    case EEXIST: return STATUS_OBJECT_NAME_COLLISION;
    case EACCES: case EPERM: case EROFS: return STATUS_ACCESS_DENIED;
    case ENOSPC: case EDQUOT: return STATUS_DISK_FULL;
    default: return STATUS_IO_DEVICE_ERROR;
    }
}

struct ObjectAttributes { be32 root, name, attributes; };
struct AnsiString { be16 length, maximum; be32 pointer; };

std::string path_of(const ObjectAttributes *attributes)
{
    const AnsiString *name = guest<AnsiString>(attributes->name);
    std::string path = name && name->pointer ? std::string(guest<char>(name->pointer), name->length) : "";
    path = path.c_str();                                         // some callers count the end mark
    const uint32_t root = attributes->root;
    if (root && root != 0xFFFFFFFD)
        if (Ref<File> directory = handle_as<File>(root)) path = directory->guest_path + "\\" + path;
    return path;
}

enum Disposition : uint32_t { SUPERSEDE, OPEN, CREATE, OPEN_IF, OVERWRITE, OVERWRITE_IF };
enum : uint32_t { INFO_SUPERSEDED, INFO_OPENED, INFO_CREATED, INFO_OVERWRITTEN, INFO_EXISTS, INFO_MISSING };
enum : uint32_t { OPTION_DIRECTORY = 1, OPTION_SYNCHRONOUS = 0x30, OPTION_NOT_DIRECTORY = 0x40, OPTION_DELETE_ON_CLOSE = 0x1000 };
constexpr uint32_t ACCESS_WRITE = 0x40000000 | 0x10000000 | 2 | 4, ACCESS_READ = 0x80000000 | 0x10000000 | 1;

uint32_t open_file(const std::string &path, uint32_t access, uint32_t disposition, uint32_t options, be32 *handle, uint32_t &information)
{
    static const bool log = x360_env("FILES");
    information = INFO_MISSING;
    const std::optional<Location> where = locate(path);
    if (!where) return STATUS_OBJECT_NAME_NOT_FOUND;
    const Found found = find(*where);
    const bool write = access & ACCESS_WRITE, replace = disposition == SUPERSEDE || disposition == OVERWRITE || disposition == OVERWRITE_IF;
    if (!found.exists && (disposition == OPEN || disposition == OVERWRITE))
        return found.parent_exists ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_PATH_NOT_FOUND;
    if (found.exists)
    {
        information = INFO_EXISTS;
        if (disposition == CREATE) return STATUS_OBJECT_NAME_COLLISION;
        if (found.directory() && (options & OPTION_NOT_DIRECTORY)) return STATUS_FILE_IS_A_DIRECTORY;
        if (!found.directory() && (options & OPTION_DIRECTORY)) return STATUS_NOT_A_DIRECTORY;
    }
    if (where->mount->read_only && (write || replace || !found.exists || (options & OPTION_DELETE_ON_CLOSE))) return STATUS_ACCESS_DENIED;
    if (!found.parent_exists) return STATUS_OBJECT_PATH_NOT_FOUND;

    File *file = new File;
    Ref<File> owner(file);
    file->guest_path = path;
    file->host = found.host;
    file->synchronous = options & OPTION_SYNCHRONOUS;
    file->readable = access & ACCESS_READ;
    file->writable = write;
    if (found.exists ? found.directory() : (bool)(options & OPTION_DIRECTORY))
    {
        file->directory = true;
        if (!found.exists && mkdir(found.host.c_str(), 0755)) return status_from_errno(errno);
    }
    else
    {
        std::string host = found.host;
        int flags = (write || replace || !found.exists ? O_RDWR : O_RDONLY) | O_CLOEXEC;
        if (!found.exists) flags |= O_CREAT;
        else if (replace)
        {
            // The old contents stay until the new ones are complete, so a crash never costs a save.
            file->unfinished = true;
            host += UNFINISHED;
            flags |= O_CREAT | O_TRUNC;
        }
        file->fd = open(host.c_str(), flags, 0644);
        if (file->fd < 0) { file->unfinished = false; return status_from_errno(errno); }
    }
    file->delete_on_close = options & OPTION_DELETE_ON_CLOSE;
    information = !found.exists ? INFO_CREATED : disposition == SUPERSEDE ? INFO_SUPERSEDED : replace ? INFO_OVERWRITTEN : INFO_OPENED;
    *handle = handle_create(owner.release());
    if (log) x360_log("files", "open %s -> %08X", path.c_str(), handle->get());
    return STATUS_SUCCESS;
}

// ---- reading and writing --------------------------------------------------------------------------------------------------------------
// The number of bytes, or -1. The GPU's write watch protects pages of physical memory; the host's read does not run our
// fault handler but fails, so the pages are opened first, and again if the GPU was quicker.
int64_t read_into_guest(int fd, uint32_t buffer, uint32_t length, uint64_t offset)
{
    uint32_t done = 0;
    for (int refused = 0; done < length; )
    {
        memory_will_write(buffer + done, length - done);
        const ssize_t n = pread(fd, guest(buffer + done), length - done, (off_t)(offset + done));
        if (n > 0) { done += (uint32_t)n; continue; }
        if (n == 0) break;
        if (errno == EINTR || (errno == EFAULT && ++refused < 1000)) continue;
        return -1;
    }
    return done;
}
int64_t write_from_guest(int fd, uint32_t buffer, uint32_t length, uint64_t offset)
{
    uint32_t done = 0;
    while (done < length)
    {
        const ssize_t n = pwrite(fd, guest(buffer + done), length - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (uint32_t)n;
    }
    return done;
}

uint32_t finish_io(File &file, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint32_t status, uint32_t information)
{
    if (status_block)
    {
        status_block[1] = information;
        store_shared(&status_block[0], status);
    }
    if (event)
    {
        KernelLock lock;
        if (Object *object = handle_peek(event, lock)) event_set(object->body, lock);
    }
    if (routine & ~1u) thread_queue_apc(current_thread(), {routine & ~1u, {context, guest_address(status_block), 0}});
    if (file.port && context) file.port->post({file.port_key, context, status, information});
    return status == STATUS_SUCCESS && !file.synchronous ? STATUS_PENDING : status;
}

uint32_t transfer(bool write, uint32_t handle, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint32_t buffer, uint32_t length, const be64 *offset)
{
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    if (file->directory) return STATUS_INVALID_PARAMETER;
    if (write && !file->writable) return STATUS_ACCESS_DENIED;
    if (event)
    {
        KernelLock lock;
        if (Object *object = handle_peek(event, lock)) event_reset(object->body);
    }
    uint32_t status = STATUS_SUCCESS, information = 0;
    {
        std::lock_guard guard(file->position_lock);
        uint64_t at = offset ? offset->get() : ~1ull;
        if (at == ~1ull) at = file->position;                    // "the current position"
        else if (at == ~0ull)                                    // "the end"
        {
            struct stat st;
            at = fstat(file->fd, &st) ? 0 : (uint64_t)st.st_size;
        }
        const int64_t n = write ? write_from_guest(file->fd, buffer, length, at) : read_into_guest(file->fd, buffer, length, at);
        if (n < 0)
        {
            status = status_from_errno(errno);
            x360_log("files", "%s of %u bytes at %llu in %s failed: %s", write ? "write" : "read", length, at, file->guest_path.c_str(), strerror(errno));
        }
        else
        {
            information = (uint32_t)n;
            file->position = at + (uint64_t)n;
            file->written |= write;
            if (!write && !n && length) status = STATUS_END_OF_FILE;
        }
    }
    return finish_io(*file.get(), event, routine, context, status_block, status, information);
}

// ---- information --------------------------------------------------------------------------------------------------------------------------
uint64_t time_of(const timespec &t) { return file_time(t.tv_sec, t.tv_nsec); }
uint64_t allocation_of(const struct stat &st) { return S_ISDIR(st.st_mode) ? 0 : ((uint64_t)st.st_size + 0xFFF) & ~0xFFFull; }
uint64_t size_of(const struct stat &st) { return S_ISDIR(st.st_mode) ? 0 : (uint64_t)st.st_size; }

void write_network_info(uint8_t *out, const struct stat &st)
{
    be64 *q = (be64 *)out;
    q[0] = time_of(st.st_birthtimespec);
    q[1] = time_of(st.st_atimespec);
    q[2] = time_of(st.st_mtimespec);
    q[3] = time_of(st.st_mtimespec);
    q[4] = allocation_of(st);
    q[5] = size_of(st);
    ((be32 *)out)[12] = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
    ((be32 *)out)[13] = 0;
}

bool matches(const char *pattern, const char *name)              // * and ?, without case
{
    for (; *pattern; pattern++, name++)
    {
        if (*pattern == '*')
        {
            for (;; name++)
            {
                if (matches(pattern + 1, name)) return true;
                if (!*name) return false;
            }
        }
        if (!*name || (*pattern != '?' && tolower((unsigned char)*pattern) != tolower((unsigned char)*name))) return false;
    }
    return !*name;
}

uint32_t answer(be32 *status_block, uint32_t status, uint32_t information = 0)
{
    if (status_block) { status_block[1] = information; status_block[0] = status; }
    return status;
}
} // namespace

// ---- for the other parts of the kernel --------------------------------------------------------------------------------------------------------
bool kernel::files_mount(const std::string &name, const std::string &host, bool read_only)
{
    struct stat st;
    if (stat(host.c_str(), &st) || !S_ISDIR(st.st_mode)) return false;
    auto mount = std::make_shared<Mount>(Mount{lower(name), host, read_only, {}});
    if (read_only) add_to_index(*mount, "", host);
    std::lock_guard guard(mounts_lock);
    std::erase_if(mounts, [&](const auto &m) { return m->name == mount->name; });
    mounts.push_back(std::move(mount));
    return true;
}
bool kernel::files_unmount(const std::string &name)
{
    const std::string key = lower(name);
    std::lock_guard guard(mounts_lock);
    return std::erase_if(mounts, [&](const auto &m) { return m->name == key; }) != 0;
}

// A new name for a device or a folder of one, e.g. "\\??\\save:" for "\\Device\\Harddisk0\\Partition1".
static std::string link_name(const AnsiString *name)
{
    std::string text = name && name->pointer ? std::string(guest<char>(name->pointer), name->length) : std::string();
    if (text.starts_with("\\??\\")) text.erase(0, 4);
    while (text.size() > 1 && text.back() == '\\') text.pop_back();
    return text;
}
EXPORT(uint32_t, ObCreateSymbolicLink, const AnsiString *link, const AnsiString *target)
{
    const std::string name = link_name(link), to = link_name(target);
    if (name.empty()) return STATUS_INVALID_PARAMETER;
    const std::optional<Location> where = locate(to);
    x360_log("files", "%s stands for %s%s", name.c_str(), to.c_str(), where ? "" : ", which is not there");
    if (!where) return STATUS_OBJECT_NAME_NOT_FOUND;
    const Found folder = find(*where);
    return folder.exists && files_mount(name, folder.host, where->mount->read_only) ? STATUS_SUCCESS : STATUS_OBJECT_PATH_NOT_FOUND;
}
EXPORT(uint32_t, ObDeleteSymbolicLink, const AnsiString *link) { return files_unmount(link_name(link)) ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND; }

bool kernel::write_file_atomically(const std::string &path, const void *data, size_t size)
{
    const std::string temporary = path + UNFINISHED;
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    const bool ok = write(fd, data, size) == (ssize_t)size && !fsync(fd);
    close(fd);
    if (ok && !rename(temporary.c_str(), path.c_str())) return true;
    unlink(temporary.c_str());
    return false;
}
bool kernel::read_whole_file(const std::string &path, std::vector<uint8_t> &data)
{
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return false;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode);
    if (ok)
    {
        data.resize((size_t)st.st_size);
        ok = read(fd, data.data(), data.size()) == st.st_size;
    }
    close(fd);
    return ok;
}

// ---- exports ------------------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, NtCreateFile, be32 *handle, uint32_t access, const ObjectAttributes *attributes, be32 *status_block, uint32_t, uint32_t, uint32_t, uint32_t disposition,
       uint32_t options)
{
    uint32_t information;
    const uint32_t status = open_file(path_of(attributes), access, disposition, options, handle, information);
    return answer(status_block, status, information);
}
EXPORT(uint32_t, NtOpenFile, be32 *handle, uint32_t access, const ObjectAttributes *attributes, be32 *status_block, uint32_t, uint32_t options)
{
    uint32_t information;
    const uint32_t status = open_file(path_of(attributes), access, OPEN, options, handle, information);
    return answer(status_block, status, information);
}

EXPORT(uint32_t, NtReadFile, uint32_t handle, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint32_t buffer, uint32_t length, const be64 *offset)
{
    return transfer(false, handle, event, routine, context, status_block, buffer, length, offset);
}
EXPORT(uint32_t, NtWriteFile, uint32_t handle, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint32_t buffer, uint32_t length, const be64 *offset)
{
    return transfer(true, handle, event, routine, context, status_block, buffer, length, offset);
}
EXPORT(uint32_t, NtFlushBuffersFile, uint32_t handle, be32 *status_block)
{
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    if (file->fd >= 0 && file->writable) fsync(file->fd);
    return answer(status_block, STATUS_SUCCESS);
}

EXPORT(uint32_t, NtQueryInformationFile, uint32_t handle, be32 *status_block, uint8_t *out, uint32_t length, uint32_t info_class)
{
    enum { STANDARD = 5, INTERNAL = 6, POSITION = 14, MODE = 16, ALIGNMENT = 17, SECTOR = 26, XCTD = 27, NETWORK_OPEN = 34 };
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    uint32_t size;
    switch (info_class)
    {
    case STANDARD: size = 24; break;
    case INTERNAL: case POSITION: size = 8; break;
    case MODE: case ALIGNMENT: case SECTOR: size = 4; break;
    case NETWORK_OPEN: size = 56; break;
    case XCTD: memset(out, 0, length); return answer(status_block, STATUS_INVALID_PARAMETER);
    default:
        x360_log("files", "query of file information %u", info_class);
        return answer(status_block, STATUS_INVALID_INFO_CLASS);
    }
    if (length < size) return answer(status_block, STATUS_INFO_LENGTH_MISMATCH);
    struct stat st;
    if (file->fd >= 0 ? fstat(file->fd, &st) : stat(file->host.c_str(), &st)) return answer(status_block, status_from_errno(errno));
    memset(out, 0, size);
    switch (info_class)
    {
    case STANDARD:
        ((be64 *)out)[0] = allocation_of(st);
        ((be64 *)out)[1] = size_of(st);
        ((be32 *)out)[4] = 1;
        out[20] = file->delete_on_close;
        out[21] = file->directory;
        break;
    case INTERNAL: *(be64 *)out = st.st_ino; break;
    case POSITION:
    {
        std::lock_guard guard(file->position_lock);
        *(be64 *)out = file->position;
        break;
    }
    case SECTOR: *(be32 *)out = (uint32_t)st.st_ino; break;      // games sort their reads by it
    case NETWORK_OPEN: write_network_info(out, st); break;
    }
    return answer(status_block, STATUS_SUCCESS, size);
}

EXPORT(uint32_t, NtSetInformationFile, uint32_t handle, be32 *status_block, const uint8_t *in, uint32_t length, uint32_t info_class)
{
    enum { RENAME = 10, DISPOSITION = 13, POSITION = 14, ALLOCATION = 19, END_OF_FILE = 20, COMPLETION = 30 };
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    switch (info_class)
    {
    case POSITION:
    {
        if (length < 8) return answer(status_block, STATUS_INFO_LENGTH_MISMATCH);
        std::lock_guard guard(file->position_lock);
        file->position = *(const be64 *)in;
        break;
    }
    case END_OF_FILE:
        if (length < 8) return answer(status_block, STATUS_INFO_LENGTH_MISMATCH);
        if (!file->writable || file->fd < 0) return answer(status_block, STATUS_ACCESS_DENIED);
        if (ftruncate(file->fd, (off_t)((const be64 *)in)->get())) return answer(status_block, status_from_errno(errno));
        file->written = true;
        break;
    case ALLOCATION: break;
    case DISPOSITION:
    {
        const std::optional<Location> where = locate(file->guest_path);
        if (where && where->mount->read_only) return answer(status_block, STATUS_ACCESS_DENIED);
        file->delete_on_close = in[0];
        break;
    }
    case RENAME:                                                 // u8 replace, u32 root, ANSI string
    {
        const AnsiString *name = (const AnsiString *)(in + 8);
        const std::string path(guest<char>(name->pointer), name->length);
        const std::optional<Location> where = locate(path);
        if (!where || where->mount->read_only || file->unfinished) return answer(status_block, STATUS_ACCESS_DENIED);
        const Found found = find(*where);
        if (!found.parent_exists) return answer(status_block, STATUS_OBJECT_PATH_NOT_FOUND);
        if (found.exists && !in[0]) return answer(status_block, STATUS_OBJECT_NAME_COLLISION);
        if (rename(file->host.c_str(), found.host.c_str())) return answer(status_block, status_from_errno(errno));
        file->host = found.host;
        file->guest_path = path;
        break;
    }
    case COMPLETION:
        file->port = handle_as<IoPort>(((const be32 *)in)[0]);
        file->port_key = ((const be32 *)in)[1];
        if (!file->port) return answer(status_block, STATUS_INVALID_HANDLE);
        break;
    default:
        x360_log("files", "setting file information %u", info_class);
        return answer(status_block, STATUS_INVALID_INFO_CLASS);
    }
    return answer(status_block, STATUS_SUCCESS);
}

EXPORT(uint32_t, NtQueryFullAttributesFile, const ObjectAttributes *attributes, uint8_t *out)
{
    const std::optional<Location> where = locate(path_of(attributes));
    if (!where) return STATUS_OBJECT_NAME_NOT_FOUND;
    const Found found = find(*where);
    if (!found.exists) return found.parent_exists ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_PATH_NOT_FOUND;
    write_network_info(out, found.st);
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtQueryDirectoryFile, uint32_t handle, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint8_t *out, uint32_t length,
       const AnsiString *pattern, uint32_t restart)
{
    constexpr uint32_t HEADER = 64;
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    if (!file->directory) return STATUS_INVALID_PARAMETER;
    std::lock_guard guard(file->position_lock);
    const bool first = !file->listing_made;
    if (first || (uint8_t)restart)
    {
        if (first)
        {
            const std::string mask = pattern && pattern->pointer && pattern->length ? std::string(guest<char>(pattern->pointer), pattern->length) : "*";
            for (std::string &name : list_directory(file->host))
                if (mask == "*.*" || matches(mask.c_str(), name.c_str())) file->listing.push_back(std::move(name));
            file->listing_made = true;
        }
        file->listed = 0;
    }
    struct stat st;
    while (file->listed < file->listing.size() && stat((file->host + "/" + file->listing[file->listed]).c_str(), &st)) file->listed++;   // deleted meanwhile
    if (file->listed == file->listing.size()) return answer(status_block, first ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES);
    const std::string &name = file->listing[file->listed];
    if (length < HEADER + name.size()) return answer(status_block, STATUS_BUFFER_OVERFLOW);
    memset(out, 0, HEADER);
    ((be32 *)out)[1] = (uint32_t)file->listed;
    be64 *q = (be64 *)(out + 8);
    q[0] = time_of(st.st_birthtimespec);
    q[1] = time_of(st.st_atimespec);
    q[2] = time_of(st.st_mtimespec);
    q[3] = time_of(st.st_mtimespec);
    q[4] = size_of(st);
    q[5] = allocation_of(st);
    ((be32 *)out)[14] = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
    ((be32 *)out)[15] = (uint32_t)name.size();
    memcpy(out + HEADER, name.data(), name.size());
    if (length > HEADER + name.size()) out[HEADER + name.size()] = 0;
    file->listed++;
    finish_io(*file.get(), event, routine, context, status_block, STATUS_SUCCESS, (uint32_t)(HEADER + name.size()));
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtQueryVolumeInformationFile, uint32_t handle, be32 *status_block, uint8_t *out, uint32_t length, uint32_t info_class)
{
    enum { VOLUME = 1, SIZE = 3, ATTRIBUTES = 5 };
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    const uint32_t size = info_class == VOLUME ? 24 : info_class == SIZE ? 24 : info_class == ATTRIBUTES ? 16 : 0;
    if (!size) return answer(status_block, STATUS_INVALID_INFO_CLASS);
    if (length < size) return answer(status_block, STATUS_INFO_LENGTH_MISMATCH);
    memset(out, 0, size);
    if (info_class == SIZE)
    {
        ((be64 *)out)[0] = 0x40000;                              // 4 GB, almost empty, in units of 16 KB
        ((be64 *)out)[1] = 0x38000;
        ((be32 *)out)[4] = 32;
        ((be32 *)out)[5] = 512;
    }
    else if (info_class == ATTRIBUTES)
    {
        ((be32 *)out)[1] = 255;
        ((be32 *)out)[2] = 4;
        memcpy(out + 12, "FATX", 4);
    }
    return answer(status_block, STATUS_SUCCESS, size);
}

EXPORT(uint32_t, NtDeviceIoControlFile, uint32_t handle, uint32_t event, uint32_t routine, uint32_t context, be32 *status_block, uint32_t code, const uint8_t *, uint32_t,
       uint8_t *out, uint32_t length)
{
    enum { DISK_GEOMETRY = 0x70000, PARTITION = 0x74004 };
    constexpr uint32_t SECTOR = 512, SECTORS = 0x800000;         // 4 GB, as NtQueryVolumeInformationFile says
    Ref<File> file = handle_as<File>(handle);
    if (!file) return STATUS_INVALID_HANDLE;
    if (code == DISK_GEOMETRY && out && length >= 8) ((be32 *)out)[0] = SECTORS, ((be32 *)out)[1] = SECTOR, length = 8;
    else if (code == PARTITION && out && length >= 16) ((be64 *)out)[0] = 0, ((be64 *)out)[1] = (uint64_t)SECTORS * SECTOR, length = 16;
    else
    {
        x360_log("files", "device control %X of %s", code, file->guest_path.c_str());
        return answer(status_block, STATUS_INVALID_PARAMETER);
    }
    return finish_io(*file.get(), event, routine, context, status_block, STATUS_SUCCESS, length);
}
EXPORT_ANSWER(NtReadFileScatter, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(NtWriteFileGather, STATUS_NOT_IMPLEMENTED)

// Drivers a title brings along, to mount its own containers. The port keeps those as folders.
EXPORT_ANSWER(IoCreateDevice, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(IoDeleteDevice, 0)
EXPORT_ANSWER(IoCheckShareAccess, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(IoSetShareAccess, 0)
EXPORT_ANSWER(IoRemoveShareAccess, 0)
EXPORT_ANSWER(IoCompleteRequest, 0)
EXPORT_ANSWER(IoInvalidDeviceRequest, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(IoDismountVolume, 0)
EXPORT_ANSWER(IoDismountVolumeByFileHandle, 0)
EXPORT_ANSWER(StfsCreateDevice, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(StfsControlDevice, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(CurlOpenTitleBackingFile, STATUS_NOT_IMPLEMENTED)

EXPORT(uint32_t, FscSetCacheElementCount, uint32_t, uint32_t) { return 0; }
EXPORT(uint32_t, FscGetCacheElementCount, uint32_t) { return 0; }
