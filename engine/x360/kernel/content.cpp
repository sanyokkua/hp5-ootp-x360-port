// SPDX-License-Identifier: MIT
// XamContent*: packages (saves) on one storage device. Folder of a package: <saves>/<type>/<name>/, with the record that
// holds its display name in <name>.record beside it and its picture in <name>.png.
#include "binding.h"
#include "package_name.h"
#include "xam.h"
#include <algorithm>
#include <filesystem>
#include <sys/mount.h>

using namespace kernel;
namespace fs = std::filesystem;

namespace
{
constexpr uint32_t DEVICE = 1;

struct ContentData
{
    be32 device, type;
    be16 display_name[128];
    char file_name[42];
    uint8_t pad[2];
};
static_assert(sizeof(ContentData) == 308);

fs::path type_folder(uint32_t type)
{
    char name[16];
    snprintf(name, sizeof name, "%08X", type);
    return fs::path(config.save_dir) / name;
}
struct Package
{
    fs::path folder, record, picture;
    explicit Package(const ContentData &data)
    {
        const std::string name = package_folder_name(data.file_name, sizeof data.file_name);
        const fs::path base = type_folder(data.type);
        folder = base / name;
        record = base / (name + ".record");
        picture = base / (name + ".png");
    }
    bool exists() const { std::error_code ignored; return fs::is_directory(folder, ignored); }
};

uint32_t create(const char *root, const ContentData *data, uint32_t flags, be32 *disposition, be32 *license)
{
    enum { CREATE_NEW = 1, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING };
    if (!root || !data || !data->file_name[0]) return ERROR_INVALID_PARAMETER;
    const uint32_t mode = flags & 15;
    const Package package(*data);
    const bool existed = package.exists();
    if (existed && mode == CREATE_NEW) return ERROR_ALREADY_EXISTS;
    if (!existed && (mode == OPEN_EXISTING || mode == TRUNCATE_EXISTING)) return ERROR_PATH_NOT_FOUND;
    std::error_code error;
    if (mode == TRUNCATE_EXISTING)
        for (const auto &entry : fs::directory_iterator(package.folder, error)) fs::remove_all(entry.path(), error);
    if (!existed || mode == CREATE_ALWAYS)                       // the files of an old package stay until they are replaced
    {
        fs::create_directories(package.folder, error);
        if (error || !write_file_atomically(package.record, data, sizeof *data))
        {
            x360_log("saves", "%s cannot be written", package.folder.c_str());
            return ERROR_ACCESS_DENIED;
        }
    }
    if (!files_mount(std::string(root) + ":", package.folder, false)) return ERROR_PATH_NOT_FOUND;
    if (disposition) *disposition = existed ? 2 : 1;
    if (license) *license = 0xFFFFFFFF;
    return 0;
}

Enumerator *list_packages(uint32_t type, uint32_t per_call)
{
    auto *list = new Enumerator(sizeof(ContentData), per_call);
    std::vector<fs::path> folders;
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(type_folder(type), error))
        if (entry.is_directory(error)) folders.push_back(entry.path());
    std::sort(folders.begin(), folders.end());
    for (const fs::path &folder : folders)
    {
        std::vector<uint8_t> record;
        if (!read_whole_file(folder.string() + ".record", record) || record.size() != sizeof(ContentData))
        {
            // Copied by hand without its record: the folder's name must do.
            record.assign(sizeof(ContentData), 0);
            ContentData *data = (ContentData *)record.data();
            const std::string name = folder.filename();
            for (size_t i = 0; i < name.size() && i < 127; i++) data->display_name[i] = (uint8_t)name[i];
            memcpy(data->file_name, name.data(), std::min(name.size(), sizeof data->file_name));
        }
        ContentData *data = (ContentData *)record.data();
        data->device = DEVICE;
        data->type = type;
        list->items.push_back(std::move(record));
    }
    return list;
}

uint64_t free_bytes()
{
    struct statfs st;
    const uint64_t most = 1ull << 30;                            // more than any game asks for, less than any counter overflows
    return statfs(config.save_dir.c_str(), &st) ? most : std::min(most, (uint64_t)st.f_bavail * st.f_bsize);
}
void write_name(be16 *out, const char *name, size_t room)
{
    size_t i = 0;
    for (; name[i] && i + 1 < room; i++) out[i] = (uint8_t)name[i];
    out[i] = 0;
}
void write_device(uint8_t *out)
{
    memset(out, 0, 80);
    ((be32 *)out)[0] = DEVICE;
    ((be32 *)out)[1] = 1;                                        // hard disk
    ((be64 *)out)[1] = 1ull << 30;
    ((be64 *)out)[2] = free_bytes();
    write_name((be16 *)(out + 24), "Hard Drive", 27);
}
bool is_device(uint32_t id) { return id <= DEVICE; }             // 0: any
} // namespace

// ---- lists ---------------------------------------------------------------------------------------------------------------------------
uint32_t kernel::enumerator_next(uint32_t handle, uint8_t *out, uint32_t size, be32 *count, Overlapped *overlapped)
{
    Ref<Enumerator> list = handle_as<Enumerator>(handle);
    if (!list) return ERROR_INVALID_PARAMETER;
    uint32_t n = 0;
    while (list->next < list->items.size() && n < list->per_call && (n + 1) * list->item_size <= size)
        memcpy(out + n++ * list->item_size, list->items[list->next++].data(), list->item_size);
    if (count) *count = n;
    if (n) return complete(overlapped, 0, n);
    if (list->next < list->items.size()) return complete(overlapped, ERROR_INSUFFICIENT_BUFFER);
    return overlapped ? complete(overlapped, ERROR_FUNCTION_FAILED, 0, 0x80070000 | ERROR_NO_MORE_FILES) : ERROR_NO_MORE_FILES;
}
EXPORT(uint32_t, XamEnumerate, uint32_t handle, uint32_t, uint8_t *buffer, uint32_t size, be32 *count, Overlapped *overlapped)
{
    return enumerator_next(handle, buffer, size, count, overlapped);
}

// ---- exports --------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XamContentCreate, uint32_t, const char *root, const ContentData *data, uint32_t flags, be32 *disposition, be32 *license, Overlapped *overlapped)
{
    return complete(overlapped, create(root, data, flags, disposition, license));
}
EXPORT(uint32_t, XamContentCreateEx, uint32_t, const char *root, const ContentData *data, uint32_t flags, be32 *disposition, be32 *license, uint32_t, uint64_t,
       Overlapped *overlapped)
{
    return complete(overlapped, create(root, data, flags, disposition, license));
}
EXPORT(uint32_t, XamContentClose, const char *root, Overlapped *overlapped)
{
    return complete(overlapped, root && files_unmount(std::string(root) + ":") ? 0u : (uint32_t)ERROR_FILE_NOT_FOUND);
}
EXPORT(uint32_t, XamContentFlush, const char *, Overlapped *overlapped) { return complete(overlapped, 0); }
EXPORT(uint32_t, XamContentDelete, uint32_t, const ContentData *data, Overlapped *overlapped)
{
    const Package package(*data);
    if (!package.exists()) return complete(overlapped, ERROR_FILE_NOT_FOUND);
    std::error_code error;
    fs::remove(package.record, error);
    fs::remove(package.picture, error);
    fs::remove_all(package.folder, error);
    return complete(overlapped, error ? (uint32_t)ERROR_ACCESS_DENIED : 0u);
}
EXPORT(uint32_t, XamContentCreateEnumerator, uint32_t, uint32_t device, uint32_t type, uint32_t, uint32_t items, be32 *buffer_size, be32 *handle)
{
    if (!items || !handle) return ERROR_INVALID_PARAMETER;
    if (!is_device(device)) return ERROR_DEVICE_NOT_CONNECTED;
    if (buffer_size) *buffer_size = items * (uint32_t)sizeof(ContentData);
    *handle = handle_create(list_packages(type, items));
    return 0;
}
// The achievements the player has: none. An empty list, as some games end when there is no list at all.
EXPORT(uint32_t, XamUserCreateAchievementEnumerator, uint32_t, uint32_t, uint64_t, uint32_t, uint32_t, uint32_t items, be32 *buffer_size, be32 *handle)
{
    constexpr uint32_t WITH_TEXTS = 500;                         // an achievement and its texts
    if (!items || !handle) return ERROR_INVALID_PARAMETER;
    if (buffer_size) *buffer_size = items * WITH_TEXTS;
    *handle = handle_create(new Enumerator(WITH_TEXTS, items));
    return 0;
}
EXPORT(uint32_t, XamContentCreateDeviceEnumerator, uint32_t, uint32_t, uint32_t items, be32 *buffer_size, be32 *handle)
{
    if (!items || !handle) return ERROR_INVALID_PARAMETER;
    auto *list = new Enumerator(80, items);
    list->items.emplace_back(80);
    write_device(list->items[0].data());
    if (buffer_size) *buffer_size = items * 80;
    *handle = handle_create(list);
    return 0;
}

EXPORT(uint32_t, XamContentSetThumbnail, uint32_t, const ContentData *data, const uint8_t *picture, uint32_t size, Overlapped *overlapped)
{
    const Package package(*data);
    if (!package.exists()) return complete(overlapped, ERROR_FILE_NOT_FOUND);
    return complete(overlapped, write_file_atomically(package.picture, picture, size) ? 0u : (uint32_t)ERROR_WRITE_FAULT);
}
EXPORT(uint32_t, XamContentGetThumbnail, uint32_t, const ContentData *data, uint8_t *picture, be32 *size, Overlapped *overlapped)
{
    std::vector<uint8_t> bytes;
    if (!read_whole_file(Package(*data).picture, bytes)) return complete(overlapped, ERROR_FILE_NOT_FOUND);
    const uint32_t room = picture ? size->get() : 0;
    *size = (uint32_t)bytes.size();
    if (room < bytes.size()) return complete(overlapped, ERROR_INSUFFICIENT_BUFFER);
    memcpy(picture, bytes.data(), bytes.size());
    return complete(overlapped, 0);
}
EXPORT(uint32_t, XamContentGetCreator, uint32_t, const ContentData *data, be32 *is_creator, be64 *xuid, Overlapped *overlapped)
{
    if (!Package(*data).exists()) return complete(overlapped, ERROR_FILE_NOT_FOUND);
    if (is_creator) *is_creator = 1;
    if (xuid) *xuid = LOCAL_XUID;
    return complete(overlapped, 0);
}
EXPORT(uint32_t, XamContentGetLicenseMask, be32 *mask, Overlapped *overlapped)
{
    if (mask) *mask = 0xFFFFFFFF;
    return complete(overlapped, 0);
}

EXPORT(uint32_t, XamContentGetDeviceState, uint32_t device, Overlapped *overlapped)
{
    return complete(overlapped, is_device(device) ? 0u : (uint32_t)ERROR_DEVICE_NOT_CONNECTED);
}
EXPORT(uint32_t, XamContentGetDeviceData, uint32_t device, uint8_t *out)
{
    if (!is_device(device)) return ERROR_DEVICE_NOT_CONNECTED;
    write_device(out);
    return 0;
}
EXPORT(uint32_t, XamContentGetDeviceName, uint32_t device, be16 *out, uint32_t room)
{
    if (!is_device(device)) return ERROR_DEVICE_NOT_CONNECTED;
    if (room < 11) return ERROR_INSUFFICIENT_BUFFER;
    write_name(out, "Hard Drive", room);
    return 0;
}
// There is one device, so nothing needs choosing. The game takes the answer once it has seen the console's window open
// and close and the overlapped is done, in this order.
EXPORT(uint32_t, XamShowDeviceSelectorUI, uint32_t, uint32_t, uint32_t, uint64_t, be32 *device, Overlapped *overlapped)
{
    if (!device || !overlapped) return ERROR_INVALID_PARAMETER;
    kernel_notify(NOTIFY_SYSTEM_UI, 1);
    *device = DEVICE;
    const uint32_t result = complete(overlapped, 0);
    kernel_notify(NOTIFY_SYSTEM_UI, 0);
    return result;
}
EXPORT_ANSWER(XamContentLaunchImage, ERROR_FILE_NOT_FOUND)
EXPORT_ANSWER(XamContentInstall, ERROR_FUNCTION_FAILED)
EXPORT_ANSWER(XamContentResolve, ERROR_NOT_FOUND)               // the path of a package that is not open
