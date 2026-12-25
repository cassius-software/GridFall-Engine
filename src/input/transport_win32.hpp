// ===========================================================================
//  input/transport_win32.hpp - Windows transport: WM_INPUT + XInput + HID out
//
//  * Raw Input (WM_INPUT) for keyboard, mouse and HID game controllers. The
//    receiving window is either the game's own HWND or a message-only window
//    created here (RIDEV_INPUTSINK, so it sees input while the console has
//    focus - used by `gridfall_runtime --input-probe`).
//  * XInput for Xbox pads, loaded at run time: xinput1_4.dll (Windows 8+), then
//    xinput1_3.dll, then xinput9_1_0.dll. Ordinal 100 (XInputGetStateEx) is
//    preferred because it reports the Guide button; the named export is the
//    fallback. No import library, no SDK header: a machine without XInput
//    still runs with keyboard, mouse and HID pads.
//  * DualSense output: the device path from RIDI_DEVICENAME is opened with
//    CreateFileW and each frame's 48 B (USB) / 78 B (Bluetooth) report goes out
//    through WriteFile. Feature report 0x05 is read once through hid.dll's
//    HidD_GetFeature (also loaded at run time) to switch Bluetooth pads to the
//    full 0x31 input report.
//
//  Every byte that comes in is handed to the decoders in transport.hpp, which
//  is where the tests are; this file only owns handles.
// ===========================================================================
#pragma once

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The Raw Input window and message pump below live in user32. MinGW links it
// by default; cl does not, so ask for it here and every MSVC route (build.bat,
// CMake, a Visual Studio project) gets it without editing a link line.
// hid.dll and the XInput DLLs are loaded at run time and need no import library.
#if defined(_MSC_VER)
#pragma comment(lib, "user32.lib")
#endif

#include <cstdio>
#include <cstring>
#include <cwchar>

#include "transport.hpp"

namespace gridfall::input::transport::win32 {

// ---------------------------------------------------------------------------
//  XInput, loaded dynamically
// ---------------------------------------------------------------------------
struct XInputApi {
    using GetStateFn = DWORD(WINAPI*)(DWORD, XInputStateRaw*);
    using SetStateFn = DWORD(WINAPI*)(DWORD, XInputVibrationRaw*);
    HMODULE    dll = nullptr;
    GetStateFn get_state = nullptr;
    SetStateFn set_state = nullptr;
    bool       has_guide = false;
    const wchar_t* loaded_name = L"";

    bool load() noexcept {
        if (dll) return true;
        static const wchar_t* const kNames[] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
        for (const wchar_t* n : kNames) {
            dll = ::LoadLibraryW(n);
            if (dll) { loaded_name = n; break; }
        }
        if (!dll) return false;
        // ordinal 100 = XInputGetStateEx (same signature, adds the Guide bit)
        get_state = reinterpret_cast<GetStateFn>(reinterpret_cast<void*>(
            ::GetProcAddress(dll, reinterpret_cast<LPCSTR>(static_cast<ULONG_PTR>(100)))));
        has_guide = get_state != nullptr;
        if (!get_state)
            get_state = reinterpret_cast<GetStateFn>(reinterpret_cast<void*>(::GetProcAddress(dll, "XInputGetState")));
        set_state = reinterpret_cast<SetStateFn>(reinterpret_cast<void*>(::GetProcAddress(dll, "XInputSetState")));
        if (!get_state) { ::FreeLibrary(dll); dll = nullptr; return false; }
        return true;
    }
    void unload() noexcept {
        if (dll) ::FreeLibrary(dll);
        *this = XInputApi{};
    }
};

struct XInputPads {
    static constexpr DWORD kSlots = 4;
    XInputApi api{};
    bool      connected[kSlots] = {};
    DWORD     last_packet[kSlots] = {};
    RawInput  state[kSlots] = {};

    // Polls all four slots. Returns the number connected. ERROR_SUCCESS == 0.
    uint32_t poll() noexcept {
        if (!api.get_state) return 0;
        uint32_t n = 0;
        for (DWORD i = 0; i < kSlots; ++i) {
            XInputStateRaw s{};
            const DWORD rc = api.get_state(i, &s);
            connected[i] = rc == ERROR_SUCCESS;
            if (!connected[i]) { state[i] = RawInput{}; continue; }
            ++n;
            if (s.packet != last_packet[i]) {
                decode_xinput(s.pad, state[i]);
                last_packet[i] = s.packet;
            }
        }
        return n;
    }
    void rumble(DWORD slot, const HapticMix& mix) noexcept {
        if (!api.set_state || slot >= kSlots || !connected[slot]) return;
        XInputVibrationRaw v = xinput_vibration(mix);
        (void)api.set_state(slot, &v);
    }
};

// ---------------------------------------------------------------------------
//  hid.dll, loaded dynamically (feature report 0x05 for Bluetooth DualSense)
// ---------------------------------------------------------------------------
struct HidApi {
    using GetFeatureFn = BOOLEAN(__stdcall*)(HANDLE, PVOID, ULONG);
    HMODULE      dll = nullptr;
    GetFeatureFn get_feature = nullptr;
    bool load() noexcept {
        if (dll) return get_feature != nullptr;
        dll = ::LoadLibraryW(L"hid.dll");
        if (!dll) return false;
        get_feature = reinterpret_cast<GetFeatureFn>(reinterpret_cast<void*>(::GetProcAddress(dll, "HidD_GetFeature")));
        return get_feature != nullptr;
    }
};

// ---------------------------------------------------------------------------
//  one raw-input HID controller (DualSense family)
// ---------------------------------------------------------------------------
struct HidPad {
    HANDLE           raw_handle = nullptr;    // hDevice from RAWINPUTHEADER
    HANDLE           file = INVALID_HANDLE_VALUE;
    DeviceDescriptor desc{};
    DualSenseSession session{};
    uint32_t         writes = 0, write_errors = 0;

    void close() noexcept {
        if (file != INVALID_HANDLE_VALUE) ::CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        raw_handle = nullptr;
    }

    // Opens the device path for output. Bluetooth is detected from the HID
    // service GUID in the path; the session also learns it from report 0x31.
    bool open(HANDLE h, HidApi& hid) noexcept {
        raw_handle = h;
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof info;
        UINT sz = sizeof info;
        if (::GetRawInputDeviceInfoW(h, RIDI_DEVICEINFO, &info, &sz) == static_cast<UINT>(-1)) return false;
        if (info.dwType != RIM_TYPEHID) return false;
        desc.vid = static_cast<uint16_t>(info.hid.dwVendorId);
        desc.pid = static_cast<uint16_t>(info.hid.dwProductId);
        wchar_t path[512] = {};
        UINT chars = 512;
        if (::GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, path, &chars) == static_cast<UINT>(-1)) return false;
        const bool bt = std::wcsstr(path, L"00001124-0000-1000-8000-00805f9b34fb") != nullptr ||
                        std::wcsstr(path, L"00001124-0000-1000-8000-00805F9B34FB") != nullptr;
        desc.bus = bt ? Bus::Bluetooth : Bus::Usb;
        std::snprintf(desc.name, sizeof desc.name, "%s", desc.pid == DUALSENSE_EDGE_PID
                      ? "DualSense Edge Wireless Controller" : "DualSense Wireless Controller");
        session.reset(desc.bus, desc.pid == DUALSENSE_EDGE_PID);
        file = ::CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE && bt && hid.load()) {
            uint8_t feature[64] = {};
            feature[0] = 0x05;
            (void)hid.get_feature(file, feature, sizeof feature);
        }
        return true;
    }

    int send_output(const ControllerState& st, ballistics::WeaponId left, ballistics::WeaponId right,
                    const HapticMix& mix) noexcept {
        if (file == INVALID_HANDLE_VALUE) return -1;
        const uint32_t n = session.build_output(st, left, right, mix);
        DWORD written = 0;
        if (::WriteFile(file, session.last_out, n, &written, nullptr) && written == n) { ++writes; return static_cast<int>(n); }
        ++write_errors;
        return -1;
    }
};

// ---------------------------------------------------------------------------
//  Raw Input receiver
// ---------------------------------------------------------------------------
struct RawInputHub {
    static constexpr uint32_t kMaxPads = 4;
    HWND          hwnd = nullptr;
    bool          owns_window = false;
    KeyMouseAccum km{};
    HidPad        pads[kMaxPads];
    uint32_t      pad_count = 0;
    HidApi        hid{};
    XInputPads    xinput{};
    uint32_t      messages = 0, hid_reports = 0;
    HANDLE        rejected[16] = {};       // HID devices that are not ours (opened once, never again)
    uint32_t      rejected_count = 0;

    static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_INPUT) {
            auto* self = reinterpret_cast<RawInputHub*>(::GetWindowLongPtrW(h, GWLP_USERDATA));
            if (self) self->on_wm_input(reinterpret_cast<HRAWINPUT>(lp));
        }
        return ::DefWindowProcW(h, msg, wp, lp);
    }

    // target == nullptr: create a message-only window and listen in the background.
    bool start(HWND target = nullptr) noexcept {
        HINSTANCE inst = ::GetModuleHandleW(nullptr);
        DWORD flags = 0;
        if (target) {
            hwnd = target;
        } else {
            WNDCLASSW wc{};
            wc.lpfnWndProc = &RawInputHub::wndproc;
            wc.hInstance = inst;
            wc.lpszClassName = L"GridfallRawInput";
            ::RegisterClassW(&wc);   // fails harmlessly if already registered
            hwnd = ::CreateWindowExW(0, wc.lpszClassName, L"gridfall input", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                     nullptr, inst, nullptr);
            if (!hwnd) return false;
            owns_window = true;
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            flags = RIDEV_INPUTSINK;
        }
        RAWINPUTDEVICE rid[4] = {};
        const USHORT usages[4] = {0x06 /*keyboard*/, 0x02 /*mouse*/, 0x04 /*joystick*/, 0x05 /*gamepad*/};
        for (int i = 0; i < 4; ++i) {
            rid[i].usUsagePage = 0x01;   // generic desktop
            rid[i].usUsage = usages[i];
            rid[i].dwFlags = flags;
            rid[i].hwndTarget = hwnd;
        }
        if (!::RegisterRawInputDevices(rid, 4, sizeof rid[0])) return false;
        (void)xinput.api.load();
        return true;
    }

    void stop() noexcept {
        for (uint32_t i = 0; i < pad_count; ++i) pads[i].close();
        pad_count = 0;
        if (owns_window && hwnd) ::DestroyWindow(hwnd);
        hwnd = nullptr;
        owns_window = false;
        xinput.api.unload();
    }

    // Pumps the thread's message queue (message-only mode) and polls XInput.
    void pump() noexcept {
        if (owns_window) {
            MSG m;
            while (::PeekMessageW(&m, hwnd, 0, 0, PM_REMOVE)) {
                ::TranslateMessage(&m);
                ::DispatchMessageW(&m);
            }
        }
        (void)xinput.poll();
    }

    // Call from the game window's WndProc for WM_INPUT when start(hwnd) was used.
    void on_wm_input(HRAWINPUT handle) noexcept {
        ++messages;
        UINT size = 0;
        if (::GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) return;
        alignas(8) uint8_t buf[1024];
        if (size > sizeof buf) return;
        if (::GetRawInputData(handle, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) return;
        const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(buf);
        switch (ri->header.dwType) {
            case RIM_TYPEKEYBOARD:
                raw_keyboard(km, ri->data.keyboard.VKey, ri->data.keyboard.Flags);
                break;
            case RIM_TYPEMOUSE:
                raw_mouse(km, ri->data.mouse.usFlags, ri->data.mouse.usButtonFlags,
                          static_cast<int32_t>(ri->data.mouse.lLastX), static_cast<int32_t>(ri->data.mouse.lLastY));
                break;
            case RIM_TYPEHID: {
                HidPad* pad = find_or_open(ri->header.hDevice);
                if (!pad) break;
                const BYTE* p = ri->data.hid.bRawData;
                for (DWORD i = 0; i < ri->data.hid.dwCount; ++i) {
                    (void)pad->session.feed(p, ri->data.hid.dwSizeHid);
                    p += ri->data.hid.dwSizeHid;
                    ++hid_reports;
                }
                break;
            }
            default:
                break;
        }
    }

private:
    HidPad* find_or_open(HANDLE h) noexcept {
        for (uint32_t i = 0; i < pad_count; ++i) if (pads[i].raw_handle == h) return &pads[i];
        for (uint32_t i = 0; i < rejected_count; ++i) if (rejected[i] == h) return nullptr;
        if (pad_count >= kMaxPads) return nullptr;
        HidPad& p = pads[pad_count];
        const bool opened = p.open(h, hid);
        if (!opened || p.desc.vid != SONY_VID || (p.desc.pid != DUALSENSE_PID && p.desc.pid != DUALSENSE_EDGE_PID)) {
            p.close();   // other HID pads are served by XInput or the generic profile
            if (rejected_count < 16) rejected[rejected_count++] = h;
            return nullptr;
        }
        ++pad_count;
        return &p;
    }
};

} // namespace gridfall::input::transport::win32

#endif // _WIN32
