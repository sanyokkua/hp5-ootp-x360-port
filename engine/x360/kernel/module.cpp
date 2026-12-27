// SPDX-License-Identifier: MIT
// Start and end: the game's image, its imports and the kernel's variables, the XEX header, the console's settings.
#include "binding.h"
#include <algorithm>
#include <cinttypes>
#include <filesystem>
#include <sys/mman.h>

namespace kernel
{
KernelConfig config;
bool trace_calls;
static uint32_t header_address;                                  // copy of the XEX header, 0: none
static std::vector<uint8_t> launch_data;

// ---- diagnostics -------------------------------------------------------------------------------------------------------------------------
void trace_enter(const char *name, const PPCContext &ctx)
{
    x360_log("ktrace", "%3u %s(%X, %X, %X, %X, %X, %X, %X, %X) lr %08X", current_thread() ? current_thread()->id : 0, name, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
             ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32, (uint32_t)ctx.lr);
}
void trace_leave(const char *name, const PPCContext &ctx) { x360_log("ktrace", "%3u %s = %X", current_thread() ? current_thread()->id : 0, name, ctx.r3.u32); }
void log_unused(const char *name, const PPCContext &ctx)
{
    x360_log("kernel", "first call of %s, which has only a fixed answer (lr %08X; %08X %08X %08X %08X)", name, (uint32_t)ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// ---- the XEX header ------------------------------------------------------------------------------------------------------------------------
enum : uint32_t
{
    HEADER_RESOURCES = 0x2FF, HEADER_IMPORTS = 0x103FF, HEADER_ENTRY = 0x10100, HEADER_BASE = 0x10201, HEADER_TLS = 0x20104, HEADER_STACK = 0x20200, HEADER_EXECUTION = 0x40006,
};

static uint32_t header_field(uint32_t header, uint32_t key)
{
    const be32 *h = guest<be32>(header);
    if (!h) return 0;
    for (uint32_t i = 0, n = h[5]; i < n; i++)
        if (h[6 + 2 * i] == key) return (key & 0xFF) <= 1 ? h[7 + 2 * i].get() : header + h[7 + 2 * i];
    return 0;
}

static bool load_header(std::string &error)
{
    if (config.xex_header_path.empty()) return true;
    FILE *file = fopen(config.xex_header_path.c_str(), "rb");
    be32 start[6];
    bool ok = file && fread(start, sizeof start, 1, file) == 1 && start[0] == 0x58455832 && start[2] >= sizeof start && start[2] < 0x100000;   // "XEX2"
    if (ok)
    {
        header_address = allocate_guest_object(start[2]);
        rewind(file);
        ok = fread(guest(header_address), 1, start[2], file) == start[2];
    }
    if (file) fclose(file);
    if (!ok) { error = config.xex_header_path + " is not the header of an Xbox 360 program"; return false; }

    // What the port did not say itself.
    auto fill = [](uint32_t &field, uint32_t value) { if (!field) field = value; };
    fill(config.entry_point, header_field(header_address, HEADER_ENTRY));
    fill(config.image_base, header_field(header_address, HEADER_BASE));
    fill(config.image_size, *guest<be32>(header_address + start[4] + 4));
    fill(config.stack_size, header_field(header_address, HEADER_STACK));
    if (const be32 *execution = guest<be32>(header_field(header_address, HEADER_EXECUTION))) fill(config.title_id, execution[3]);
    if (const be32 *tls = guest<be32>(header_field(header_address, HEADER_TLS)); tls && !config.tls_data)
    {
        config.tls_slots = tls[0];
        config.tls_data = tls[1];
        config.tls_data_size = tls[2];
        config.tls_raw_size = tls[3];
    }
    return true;
}

// ---- the image ------------------------------------------------------------------------------------------------------------------------------
static bool load_image(std::string &error)
{
    if (config.image_base != PPC_IMAGE_BASE || config.image_size != PPC_IMAGE_SIZE)
    {
        error = "the game's program is not the version this port was made from";
        return false;
    }
    std::vector<uint8_t> image;
    if (!read_whole_file(config.image_path, image)) { error = "cannot read " + config.image_path; return false; }
    // The table of translated functions lies right behind the image: one pointer for each instruction.
    const uint64_t size = PPC_IMAGE_SIZE + PPC_CODE_SIZE * 2;
    if (mmap(x360_base + PPC_IMAGE_BASE, (size + 0x3FFF) & ~0x3FFFull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED)
    {
        error = "no memory for the game's program";
        return false;
    }
    memcpy(x360_base + PPC_IMAGE_BASE, image.data(), std::min<size_t>(image.size(), PPC_IMAGE_SIZE));
    uint8_t *base = x360_base;
    for (const PPCFuncMapping *m = PPCFuncMappings; m->guest; m++)
        if (m->guest - PPC_CODE_BASE < PPC_CODE_SIZE) PPC_LOOKUP_FUNC(base, m->guest) = m->host;
    return true;
}

static uint32_t time_stamp_bundle;

static uint32_t make_variable(const std::string &name)
{
    const uint32_t block = allocate_guest_object(0x1000);        // roomy: nobody knows how much of an unknown one is read
    if (name == "KeTimeStampBundle") time_stamp_bundle = block;
    else if (name == "ExLoadedCommandLine")
    {
        const char *more = getenv("X360_COMMAND_LINE");          // for tests: what an engine takes there, as a level to start in
        snprintf(guest<char>(block), 0x1000, "\"default.xex\"%s%s", more ? " " : "", more ? more : "");
    }
    else if (name == "VdGpuClockInMHz") *guest<be32>(block) = 500;
    else if (name == "VdHSIOCalibrationLock") initialize_critical_section(block, 10000);
    else if (name == "XboxKrnlVersion") { be16 *v = guest<be16>(block); v[0] = 2; v[1] = 0; v[2] = 0xFFFF; v[3] = 0x8000; }
    else if (name == "XboxHardwareInfo") { *guest<be32>(block) = 0x20; *guest(block + 4) = 6; }      // a hard disk; six processors
    else if (name == "XexExecutableModuleHandle")
    {
        const uint32_t module = allocate_guest_object(0x100);
        be32 *m = guest<be32>(module);
        for (int link : {0, 2, 4}) m[link] = m[link + 1] = module + 4 * link;
        m[7] = config.image_base;
        m[8] = config.image_size;
        m[14] = config.image_size;
        m[15] = config.entry_point;
        m[22] = header_address;
        *guest<be32>(block) = module;
    }
    return block;
}

// The header lists for each imported function its pointer slot and then its thunk. Games also call through the slots,
// so those must hold the address of the thunk, which has an entry in the function table like any other function.
static void fill_import_slots()
{
    const uint32_t imports = header_field(header_address, HEADER_IMPORTS);
    if (!imports) return;
    const be32 *h = guest<be32>(imports);
    uint32_t library = imports + 12 + h[1];
    for (uint32_t i = 0, n = h[2]; i < n; i++)
    {
        const be32 *l = guest<be32>(library);
        const uint32_t count = l[9] & 0xFFFF;
        for (uint32_t r = 0; r + 1 < count; r++)
        {
            const uint32_t slot = l[10 + r], next = l[11 + r];
            const bool slot_is_data = slot - PPC_CODE_BASE >= PPC_CODE_SIZE, next_is_code = next - PPC_CODE_BASE < PPC_CODE_SIZE;
            if (slot_is_data && next_is_code && slot - config.image_base < config.image_size) *guest<be32>(slot) = next;
        }
        library += l[0];
    }
}

static void bind_imports()
{
    uint8_t *base = x360_base;
    fill_import_slots();
    for (size_t i = 0; i < x360_import_count; i++)
    {
        const X360Import &import = x360_imports[i];
        if (!import.function) *guest<be32>(import.address) = make_variable(import.name);
        else if (import.address - PPC_CODE_BASE < PPC_CODE_SIZE) PPC_LOOKUP_FUNC(base, import.address) = (PPCFunc *)import.function;
    }
    if (!time_stamp_bundle) time_stamp_bundle = allocate_guest_object(0x100);
}
} // namespace kernel

using namespace kernel;

bool kernel_init(const KernelConfig &wanted, std::string &error)
{
    config = wanted;
    trace_calls = x360_env("KTRACE");
    std::error_code ignored;
    for (const std::string *dir : {&config.save_dir, &config.cache_dir})
        if (!dir->empty()) std::filesystem::create_directories(*dir, ignored);
    if (!memory_init(error) || !load_header(error) || !load_image(error)) return false;
    bind_imports();
    for (const char *name : {"\\Device\\Cdrom0", "D:", "game:"})
        if (!files_mount(name, config.game_dir, true)) { error = "the game's folder is missing: " + config.game_dir; return false; }
    if (!config.cache_dir.empty())
        for (const char *name : {"cache", "cache0", "cache1"})
        {
            const std::string dir = config.cache_dir + "/" + name;
            std::filesystem::create_directories(dir, ignored);
            files_mount(std::string(name) + ":", dir, false);
            if (name[5]) files_mount(std::string("\\Device\\Harddisk0\\Cache") + name[5], dir, false);
        }
    user_init();
    if (!clock_start(time_stamp_bundle)) { error = "the clock thread cannot be started"; return false; }
    return true;
}

void kernel_run() { threads_run_main(); }
bool kernel_running() { return !stopping && threads_alive(); }
void kernel_stop()
{
    threads_stop();
    clock_stop();
}

// ---- exports: the module ---------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, RtlImageXexHeaderField, uint32_t header, uint32_t key) { return header_field(header, key); }
EXPORT(uint32_t, XexCheckExecutablePrivilege, uint32_t) { return 0; }
EXPORT(uint32_t, XexGetModuleHandle, const char *name, be32 *module)
{
    *module = 0;
    if (name && strcasecmp(name, "default.xex")) return STATUS_DLL_NOT_FOUND;       // xam and the kernel: asked for functions newer than the game
    for (size_t i = 0; i < x360_import_count; i++)
        if (!strcmp(x360_imports[i].name, "XexExecutableModuleHandle")) *module = guest<be32>(*guest<be32>(x360_imports[i].address))->get();
    return *module ? STATUS_SUCCESS : STATUS_DLL_NOT_FOUND;
}
EXPORT(uint32_t, XamGetExecutionId, be32 *out)
{
    *out = header_field(header_address, HEADER_EXECUTION);
    return *out ? 0u : (uint32_t)ERROR_NOT_FOUND;
}
EXPORT(uint32_t, XamGetSystemVersion) { return 0; }
EXPORT(uint32_t, XGetLanguage) { return config.language; }
EXPORT(uint32_t, XGetGameRegion) { return 0xFF; }                 // North America; "all regions" makes some games choose another English
EXPORT(uint32_t, XGetAVPack) { return 8; }                       // HDMI
EXPORT(void, ExRegisterTitleTerminateNotification, uint32_t, uint32_t) {}    // the program ends at once, there is nobody to tell
EXPORT_ANSWER(XCustomSetAction, 0)

// The parts of the program with a name of their own: name (8 bytes), address, size.
EXPORT(uint32_t, XexGetModuleSection, uint32_t, const char *name, be32 *data, be32 *size)
{
    constexpr uint32_t STATUS_NOT_FOUND = 0xC0000225;
    const uint32_t list = header_field(header_address, HEADER_RESOURCES);
    for (uint32_t at = list + 4; list && name && at + 16 <= list + *guest<be32>(list); at += 16)
        if (!strncmp(guest<char>(at), name, 8))
        {
            if (data) *data = guest<be32>(at)[2];
            if (size) *size = guest<be32>(at)[3];
            return STATUS_SUCCESS;
        }
    x360_log("kernel", "the program has no part \"%.8s\"", name ? name : "");
    return STATUS_NOT_FOUND;
}
// No other module is ever loaded, and nothing may be asked for by its number.
EXPORT(uint32_t, XexLoadImage, const char *path, uint32_t, uint32_t, be32 *module)
{
    x360_log("kernel", "the game wants to load the module %s", path ? path : "");
    if (module) *module = 0;
    return STATUS_NO_SUCH_FILE;
}
EXPORT_ANSWER(XexUnloadImage, 0)
EXPORT(uint32_t, XexGetProcedureAddress, uint32_t module, uint32_t number, be32 *address)
{
    constexpr uint32_t STATUS_ENTRY_POINT_NOT_FOUND = 0xC0000263;
    x360_log("kernel", "the game asks for function %X of module %08X", number, module);
    if (address) *address = 0;
    return STATUS_ENTRY_POINT_NOT_FOUND;
}

// ---- exports: leaving --------------------------------------------------------------------------------------------------------------------------
[[noreturn]] static void leave_title()
{
    port_title_exit();
    thread_exit(0);
}
EXPORT(void, XamLoaderTerminateTitle) { leave_title(); }
EXPORT(void, XamLoaderLaunchTitle, const char *path, uint32_t)
{
    x360_log("kernel", "the game starts %s", path ? path : "the dashboard");
    leave_title();
}
EXPORT(void, HalReturnToFirmware, uint32_t reason)
{
    x360_log("kernel", "HalReturnToFirmware(%u)", reason);
    cpu_report("the game gives up");
    leave_title();
}
EXPORT(uint32_t, XamLoaderSetLaunchData, const uint8_t *data, uint32_t size)
{
    launch_data.assign(data, data + (data ? size : 0));
    return 0;
}
EXPORT(uint32_t, XamLoaderGetLaunchDataSize, be32 *size)
{
    *size = (uint32_t)launch_data.size();
    return launch_data.empty() ? (uint32_t)ERROR_NOT_FOUND : 0u;
}
EXPORT(uint32_t, XamLoaderGetLaunchData, uint8_t *out, uint32_t size)
{
    if (launch_data.empty()) return ERROR_NOT_FOUND;
    memcpy(out, launch_data.data(), std::min<size_t>(size, launch_data.size()));
    return 0;
}

// ---- exports: the console's settings -------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, ExGetXConfigSetting, uint16_t category, uint16_t id, uint8_t *out, uint16_t size, be16 *needed)
{
    constexpr uint32_t SECURED = 2, USER = 3, REGION_USA = 0x1000, VIDEO_FLAGS = 0x40000;
    uint32_t value = 0;                                          // the time zone's names, dates and biases stay 0
    uint16_t length = 4;
    if (category == SECURED && id == 2) value = REGION_USA;
    if (category == USER)
        switch (id)
        {
        case 9: value = config.language; break;
        case 0xA: value = VIDEO_FLAGS; break;
        case 0xC: value = 1; break;
        case 0xE: value = 103; length = 1; break;                // country: United States
        }
    if (needed) *needed = length;
    if (!out) return STATUS_SUCCESS;
    if (size < length) return STATUS_BUFFER_TOO_SMALL;
    if (length == 1) *out = (uint8_t)value;
    else *(be32 *)out = value;
    return STATUS_SUCCESS;
}
