// SPDX-License-Identifier: MIT
// xam: the player and the profile, notifications, pads, the console's own windows, and messages to its applications.
#include "xam.h"
#include "binding.h"
#include <algorithm>
#include <map>

namespace kernel
{
// ---- asynchronous answers ------------------------------------------------------------------------------------------------------------
uint32_t complete(Overlapped *overlapped, uint32_t error, uint32_t length, uint32_t extended_error)
{
    if (!overlapped) return error;
    overlapped->length = length;
    overlapped->extended_error = extended_error ? extended_error : error ? 0x80070000 | error : 0;
    store_shared(&overlapped->error, error);                     // last: the game polls this word
    if (const uint32_t event = overlapped->event)
    {
        KernelLock lock;
        if (Object *object = handle_peek(event, lock)) event_set(object->body, lock);
    }
    if (const uint32_t routine = overlapped->routine) thread_queue_apc(current_thread(), {routine, {error, length, guest_address(overlapped)}});
    return ERROR_IO_PENDING;
}

// ---- notifications ---------------------------------------------------------------------------------------------------------------------
struct Listener : Object
{
    static constexpr Kind KIND = Kind::Listener;
    struct Message { uint32_t id, value; };
    const uint64_t areas;
    std::deque<Message> messages;                                // under the kernel lock, as the list of listeners
    explicit Listener(uint64_t areas);
    ~Listener() override;
};
static std::vector<Listener *> listeners;

Listener::Listener(uint64_t areas) : Object(KIND, Dispatcher::ManualEvent, 0), areas(areas)
{
    KernelLock lock;
    listeners.push_back(this);
}
Listener::~Listener()
{
    KernelLock lock;
    std::erase(listeners, this);
}

// ---- the profile -------------------------------------------------------------------------------------------------------------------------
// Settings the game stored, in <saves>/profile.bin: per entry the id, the length and the value's bytes (as the game has them).
static std::map<uint32_t, std::vector<uint8_t>> settings;
static std::mutex settings_lock;
static std::string profile_path() { return config.save_dir + "/profile.bin"; }
static constexpr char PROFILE_MAGIC[8] = {'X', '3', '6', '0', 'P', 'R', 'F', '1'};

void user_init()
{
    std::vector<uint8_t> file;
    if (!read_whole_file(profile_path(), file)) return;
    if (file.size() < 8 || memcmp(file.data(), PROFILE_MAGIC, 8)) { x360_log("saves", "profile.bin is damaged and is not used"); return; }
    for (size_t at = 8; at + 8 <= file.size(); )
    {
        uint32_t id, length;
        memcpy(&id, &file[at], 4);
        memcpy(&length, &file[at + 4], 4);
        if (length > file.size() - at - 8) break;
        settings[id].assign(file.begin() + (long)at + 8, file.begin() + (long)(at + 8 + length));
        at += 8 + length;
    }
}
static bool save_profile()
{
    std::vector<uint8_t> file(PROFILE_MAGIC, PROFILE_MAGIC + 8);
    for (const auto &[id, value] : settings)
    {
        const uint32_t head[2] = {id, (uint32_t)value.size()};
        file.insert(file.end(), (const uint8_t *)head, (const uint8_t *)(head + 2));
        file.insert(file.end(), value.begin(), value.end());
    }
    return write_file_atomically(profile_path(), file.data(), file.size());
}

struct SettingRecord                                              // 40 bytes
{
    be32 source, pad0;                                           // 0 none, 1 the console's default, 2 set by the title
    be32 user, pad1;
    be32 id, pad2;
    uint8_t type, pad3[7];
    be32 value[2];                                               // or size and address
};
static_assert(sizeof(SettingRecord) == 40);

static bool is_block(uint32_t id) { return id >> 28 == 4 || id >> 28 == 6; }   // text, binary

static uint32_t default_setting(uint32_t id)
{
    switch (id)
    {
    case 0x10040003: return 3;                                   // vibration on
    case 0x10040006: return 0xFA;
    case 0x1004000E: return 0x64;
    case 0x10040012: return 1;
    case 0x1004001D: return 0xFFFF0000;
    case 0x1004001E: return 0xFF00FF00;
    case 0x10040022: return 1;
    default: return 0;
    }
}

uint32_t read_settings(uint32_t user, uint32_t count, const be32 *ids, be32 *size, uint32_t buffer)
{
    if (user && user != 0xFF) return ERROR_NO_SUCH_USER;
    if (!count || !ids || !size) return ERROR_INVALID_PARAMETER;
    std::lock_guard guard(settings_lock);
    uint32_t needed = 8 + 40 * count;
    for (uint32_t i = 0; i < count; i++)
        if (is_block(ids[i])) needed += ((ids[i] >> 16 & 0xFFF) + 7) & ~7u;
    if (*size < needed || !buffer) { *size = needed; return ERROR_INSUFFICIENT_BUFFER; }
    be32 *head = guest<be32>(buffer);
    head[0] = count;
    head[1] = buffer + 8;
    uint32_t data = buffer + 8 + 40 * count;
    for (uint32_t i = 0; i < count; i++)
    {
        const uint32_t id = ids[i];
        SettingRecord *record = guest<SettingRecord>(buffer + 8 + 40 * i);
        memset((void *)record, 0, sizeof *record);
        record->user = user == 0xFF ? 0 : user;
        record->id = id;
        record->type = (uint8_t)(id >> 28);
        auto stored = settings.find(id);
        record->source = stored != settings.end() ? 2 : is_block(id) ? 0 : 1;
        if (!is_block(id))
        {
            if (stored != settings.end()) memcpy((void *)record->value, stored->second.data(), std::min<size_t>(8, stored->second.size()));
            else record->value[0] = default_setting(id);
        }
        else if (stored != settings.end())
        {
            const uint32_t length = std::min<uint32_t>((uint32_t)stored->second.size(), id >> 16 & 0xFFF);
            memcpy(guest(data), stored->second.data(), length);
            record->value[0] = length;
            record->value[1] = data;
            data += (length + 7) & ~7u;
        }
    }
    return 0;
}

uint32_t write_settings(uint32_t user, uint32_t count, const SettingRecord *records)
{
    if (user && user != 0xFF) return ERROR_NO_SUCH_USER;
    if (!count || !records) return ERROR_INVALID_PARAMETER;
    std::lock_guard guard(settings_lock);
    for (uint32_t i = 0; i < count; i++)
    {
        const SettingRecord &r = records[i];
        const uint8_t *bytes = is_block(r.id) ? guest(r.value[1]) : (const uint8_t *)r.value;
        const uint32_t length = is_block(r.id) ? std::min(r.value[0].get(), r.id >> 16 & 0xFFFu) : 8;
        settings[r.id].assign(bytes, bytes + (bytes ? length : 0));
    }
    return save_profile() ? 0 : ERROR_WRITE_FAULT;
}

// ---- messages to the console's applications ---------------------------------------------------------------------------------------------------
constexpr uint32_t E_FAIL = 0x80004005, E_INVALID_ARGUMENT = 0x80070057, E_NOT_FOUND = 0x80070490;

// The music player: always idle and without lists, so the game plays its own soundtrack. The arguments are
// {client, value or address, ...}.
static uint32_t music_message(uint32_t message, be32 *arguments)
{
    enum { STATE_CHANGED = 0x0A000001, BEHAVIOUR_CHANGED = 0x0A000002, CONTROLLER_CHANGED = 0x0A000003 };
    static std::atomic<uint32_t> mode{0}, repeat{0}, flags{0};
    static std::atomic<float> volume{1.0f};
    auto out = [&](int i, uint32_t value) { if (arguments[i]) *guest<be32>(arguments[i]) = value; };
    if (!arguments) return E_INVALID_ARGUMENT;
    switch (message)
    {
    case 0x70002: return E_NOT_FOUND;                            // play a list
    case 0x70003: case 0x70004: case 0x70005: kernel_notify(STATE_CHANGED, 0); return 0;   // continue, stop, pause
    case 0x70006: case 0x70007: return E_NOT_FOUND;              // next, previous
    case 0x70008: mode = arguments[1]; repeat = arguments[2]; flags = arguments[3]; kernel_notify(BEHAVIOUR_CHANGED, 0); return 0;
    case 0x70009: out(1, 0); return 0;                           // state: idle
    case 0x7000B: if (arguments[1]) *guest<bef32>(arguments[1]) = volume.load(); return 0;
    case 0x7000C: volume = ((bef32 *)arguments)[1]; return 0;
    case 0x70013: return 0;
    case 0x7001A: kernel_notify(CONTROLLER_CHANGED, 0); return 0;
    case 0x7001B: out(1, 0); out(2, 0); return 0;                // the title is in control
    case 0x70029: out(1, mode); out(2, repeat); out(3, flags); return 0;
    case 0x7002E: out(2, 4 + 128 * arguments[1]); return 0;
    default: return E_FAIL;
    }
}

static uint32_t application_message(uint32_t application, uint32_t message, be32 *arguments)
{
    switch (application)
    {
    case 0xFA: return music_message(message, arguments);
    case 0xFB:                                                   // contexts and properties (rich presence), achievements
        if (message >= 0xB0006 && message <= 0xB0008) return 0;
        return E_FAIL;
    case 0xFC: return E_FAIL;                                    // online
    default: return E_INVALID_ARGUMENT;
    }
}
} // namespace kernel

using namespace kernel;

void kernel_notify(uint32_t id, uint32_t value)
{
    KernelLock lock;
    for (Listener *listener : listeners)
        if (listener->areas >> (id >> 16 & 63) & 1)
        {
            listener->messages.push_back({id, value});
            event_set(listener->body, lock);
        }
}

// ---- exports: notifications ------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XamNotifyCreateListener, uint64_t areas, uint32_t) { return handle_create(new Listener(areas)); }
EXPORT(uint32_t, XNotifyGetNext, uint32_t handle, uint32_t wanted, be32 *id, be32 *value)
{
    Listener::Message message;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object || object->kind != Kind::Listener) return 0;
        Listener *listener = static_cast<Listener *>(object);
        auto it = std::find_if(listener->messages.begin(), listener->messages.end(), [&](const auto &m) { return !wanted || m.id == wanted; });
        if (it == listener->messages.end()) return 0;
        message = *it;
        listener->messages.erase(it);
        if (listener->messages.empty()) event_reset(listener->body);
    }
    if (id) *id = message.id;
    if (value) *value = message.value;
    return 1;
}

// ---- exports: the player -------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XamUserGetSigninState, uint32_t user) { return user == 0; }   // 1: a local profile, not online
EXPORT(uint32_t, XamUserGetXUID, uint32_t user, uint32_t, be64 *xuid)
{
    if (user) { if (xuid) *xuid = 0; return ERROR_NO_SUCH_USER; }
    if (xuid) *xuid = LOCAL_XUID;
    return 0;
}
EXPORT(uint32_t, XamUserGetName, uint32_t user, char *name, uint32_t size)
{
    if (user) return ERROR_NO_SUCH_USER;
    if (name && size) strlcpy(name, "Player", size);
    return 0;
}
EXPORT(uint32_t, XamUserGetSigninInfo, uint32_t user, uint32_t, uint8_t *out)
{
    if (out) memset(out, 0, 40);
    if (user || !out) return ERROR_NO_SUCH_USER;
    *(be64 *)out = LOCAL_XUID;
    ((be32 *)out)[3] = 1;                                        // the state, as XamUserGetSigninState
    strlcpy((char *)out + 24, "Player", 16);
    return 0;
}
EXPORT(uint32_t, XamUserCheckPrivilege, uint32_t user, uint32_t, be32 *result)
{
    if (user) return ERROR_NO_SUCH_USER;
    if (result) *result = 0;
    return 0;
}
EXPORT(uint32_t, XamUserReadProfileSettings, uint32_t, uint32_t user, uint32_t, uint32_t, uint32_t count, const be32 *ids, be32 *size, uint32_t buffer, Overlapped *overlapped)
{
    return complete(overlapped, read_settings(user, count, ids, size, buffer));
}
EXPORT(uint32_t, XamUserWriteProfileSettings, uint32_t, uint32_t user, uint32_t count, const SettingRecord *records, Overlapped *overlapped)
{
    return complete(overlapped, write_settings(user, count, records));
}
EXPORT(uint32_t, XamUserAreUsersFriends, uint32_t, uint32_t, uint32_t, be32 *result, Overlapped *overlapped)
{
    if (result) *result = 0;
    return complete(overlapped, 0);
}

// ---- exports: pads --------------------------------------------------------------------------------------------------------------------------------
std::atomic<uint64_t> x360_input_read_at;                       // for X360_PICTURE_LOG: when the game last looked at a pad (ns)
static bool read_pad(uint32_t user, PadState &pad) { return input_read(user == 0xFF ? 0 : (int)user, pad); }

EXPORT(uint32_t, XamInputGetState, uint32_t user, uint32_t, uint8_t *out)
{
    PadState pad{};
    if (user > 3 && user != 0xFF) return ERROR_INVALID_PARAMETER;
    if (!read_pad(user, pad)) return ERROR_DEVICE_NOT_CONNECTED;
    if (!out) return 0;
    x360_input_read_at = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    *(be32 *)out = pad.packet;
    *(be16 *)(out + 4) = pad.buttons;
    out[6] = pad.left_trigger;
    out[7] = pad.right_trigger;
    be16 *sticks = (be16 *)(out + 8);
    sticks[0] = (uint16_t)pad.lx;
    sticks[1] = (uint16_t)pad.ly;
    sticks[2] = (uint16_t)pad.rx;
    sticks[3] = (uint16_t)pad.ry;
    return 0;
}
EXPORT(uint32_t, XamInputGetCapabilities, uint32_t user, uint32_t, uint8_t *out)
{
    PadState pad{};
    if (user > 3 && user != 0xFF) return ERROR_INVALID_PARAMETER;
    if (!read_pad(user, pad)) return ERROR_DEVICE_NOT_CONNECTED;
    if (!out) return 0;
    static constexpr uint8_t gamepad[20] = {1, 1, 0, 0, 0xF3, 0xFF, 0xFF, 0xFF, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF};
    memcpy(out, gamepad, sizeof gamepad);
    return 0;
}
EXPORT(uint32_t, XamInputSetState, uint32_t user, uint32_t, const be16 *motors)
{
    PadState pad{};
    if (user > 3 && user != 0xFF) return ERROR_INVALID_PARAMETER;
    if (!read_pad(user, pad)) return ERROR_DEVICE_NOT_CONNECTED;
    if (motors) input_rumble(user == 0xFF ? 0 : (int)user, motors[0], motors[1]);
    return 0;
}
EXPORT(uint32_t, XamInputGetKeystrokeEx, uint32_t, uint32_t, uint32_t) { return ERROR_EMPTY; }

// ---- exports: headset -----------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XamVoiceHeadsetPresent, uint32_t) { return 0; }
EXPORT(uint32_t, XamVoiceCreate, uint32_t, uint32_t, be32 *voice)
{
    if (voice) *voice = 0;
    return ERROR_ACCESS_DENIED;
}
EXPORT(uint32_t, XamVoiceClose, uint32_t) { return 0; }
EXPORT(uint32_t, XamVoiceSubmitPacket, uint32_t, uint32_t, uint32_t) { return 0; }

// ---- exports: the console's windows ------------------------------------------------------------------------------------------------------------------
// They open and close at once, which the game is told as usual.
static uint32_t show_window(Overlapped *overlapped, uint32_t error = 0)
{
    kernel_notify(NOTIFY_SYSTEM_UI, 1);
    const uint32_t result = complete(overlapped, error);
    kernel_notify(NOTIFY_SYSTEM_UI, 0);
    return result;
}
EXPORT(uint32_t, XamShowSigninUI, uint32_t, uint32_t) { return show_window(nullptr); }
EXPORT(uint32_t, XamShowKeyboardUI, uint32_t, uint32_t, const be16 *text, const be16 *, const be16 *, be16 *result, uint32_t room, Overlapped *overlapped)
{
    static constexpr char name[] = "Player";
    for (uint32_t i = 0; result && i < room; i++)
    {
        result[i] = i + 1 == room ? 0 : text && text[0] ? text[i].get() : (uint16_t)name[i];
        if (!result[i]) break;
    }
    return show_window(overlapped);
}
EXPORT(uint32_t, XamShowMessageBoxUI, uint32_t, const be16 *title, const be16 *text, uint32_t, uint32_t, uint32_t focus, uint32_t, be32 *result, Overlapped *overlapped)
{
    auto plain = [](const be16 *p) { std::string s; for (; p && *p; p++) s += *p < 128 ? (char)p->get() : '?'; return s; };
    x360_log("game", "message box \"%s\": %s", plain(title).c_str(), plain(text).c_str());
    if (result) *result = focus;
    return show_window(overlapped);
}

// ---- exports: messages -----------------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XMsgInProcessCall, uint32_t application, uint32_t message, be32 *arguments, uint32_t) { return application_message(application, message, arguments); }
EXPORT(uint32_t, XMsgSystemProcessCall, uint32_t application, uint32_t message, be32 *arguments, uint32_t) { return application_message(application, message, arguments); }
static uint32_t start_request(uint32_t application, uint32_t message, Overlapped *overlapped, be32 *arguments)
{
    const uint32_t result = application_message(application, message, arguments);
    if (!overlapped) return result;
    return complete(overlapped, result >> 16 == 0x8007 ? result & 0xFFFF : result ? (uint32_t)ERROR_FUNCTION_FAILED : 0, 0, result);
}
EXPORT(uint32_t, XMsgStartIORequest, uint32_t application, uint32_t message, Overlapped *overlapped, be32 *arguments, uint32_t)
{
    return start_request(application, message, overlapped, arguments);
}
EXPORT(uint32_t, XMsgStartIORequestEx, uint32_t application, uint32_t message, Overlapped *overlapped, be32 *arguments, uint32_t, uint32_t)
{
    return start_request(application, message, overlapped, arguments);
}
EXPORT(uint32_t, XMsgCancelIORequest, uint32_t, uint32_t) { return 0; }

// ---- sound --------------------------------------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, XAudioGetSpeakerConfig, be32 *flags)
{
    if (flags) *flags = 0x00010001;                              // surround, analogue and digital: mixed down by our output
    return 0;
}

// ---- online things: there is no service, there are no friends ---------------------------------------------------------------------------------------------
#define OFFLINE(name) EXPORT_ANSWER(name, ERROR_FUNCTION_FAILED)
OFFLINE(XamShowSigninUIp)
OFFLINE(XamShowFriendsUI)
OFFLINE(XamShowPlayersUI)
OFFLINE(XamShowMessagesUI)
OFFLINE(XamShowQuickChatUI)
OFFLINE(XamShowVoiceMailUI)
OFFLINE(XamShowGamerCardUIForXUID)
OFFLINE(XamShowAchievementsUI)
OFFLINE(XamShowPlayerReviewUI)
OFFLINE(XamShowMarketplaceUI)
OFFLINE(XamShowMessageBoxUIEx)
OFFLINE(XamShowMessageComposeUI)
OFFLINE(XamShowGameInviteUI)
OFFLINE(XamShowFriendRequestUI)
OFFLINE(XamUserCreateStatsEnumerator)
OFFLINE(XamUserCreatePlayerEnumerator)
OFFLINE(XamReadTileToTexture)
OFFLINE(XamParseGamerTileKey)
OFFLINE(XamWriteGamerTile)
EXPORT_ANSWER(XNotifyPositionUI, 0)                 // where the console's own messages show: there are none
EXPORT_ANSWER(XamCreateEnumeratorHandle, E_FAIL)
EXPORT_ANSWER(XamGetPrivateEnumStructureFromHandle, E_FAIL)
EXPORT_ANSWER(XamSessionCreateHandle, E_FAIL)
EXPORT_ANSWER(XamSessionRefObjByHandle, E_FAIL)
EXPORT_ANSWER(XamUserGetOnlineCountryFromXUID, 0)
EXPORT_ANSWER(XamUserGetMembershipTierFromXUID, 0)
EXPORT_ANSWER(XNetLogonGetMachineID, E_FAIL)
EXPORT_ANSWER(Refresh, 0)
EXPORT(uint32_t, XNetLogonGetTitleID, uint32_t) { return config.title_id; }
EXPORT(uint32_t, XamShowDirtyDiscErrorUI, uint32_t)
{
    x360_log("kernel", "the game says that its disc cannot be read");
    port_title_exit();
    thread_exit(0);
}
