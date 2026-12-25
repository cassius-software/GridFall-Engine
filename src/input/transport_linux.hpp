// ===========================================================================
//  input/transport_linux.hpp - Linux / Steam Deck transport: evdev + hidraw
//
//  evdev  (/dev/input/eventN): every gamepad, keyboard and mouse the kernel
//         drives. Non-blocking reads of struct input_event, ranges from
//         EVIOCGABS, identity from EVIOCGID / EVIOCGNAME, SYN_DROPPED recovery
//         by re-reading EVIOCGKEY + EVIOCGABS.
//  hidraw (/dev/hidrawN): raw reports for the DualSense family, so the game can
//         write the 48-byte USB / 78-byte Bluetooth output report (adaptive
//         triggers, lightbar, mute LED) - evdev has no way to send those.
//         Reading feature report 0x05 (calibration) switches a Bluetooth pad
//         from the 10-byte simple report to the full 0x31 report.
//
//  Both backends take an already-open fd as well as a path, so the tests feed
//  them through pipes and SOCK_SEQPACKET socketpairs with the same read/write
//  syscalls a real node uses. Permissions: content/data/70-gridfall-input.rules
//  grants the logged-in user access to Sony hidraw nodes (uaccess).
//
//  linux/input.h and linux/hidraw.h are the kernel's userspace ABI headers
//  (covered by the Linux-syscall-note); they are included from the system, not
//  vendored, and no kernel code is used.
// ===========================================================================
#pragma once

#if defined(__linux__)

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "transport.hpp"

namespace gridfall::input::transport::linux_io {

// ---------------------------------------------------------------------------
//  evdev
// ---------------------------------------------------------------------------
struct EvdevDevice {
    int              fd = -1;
    bool             owns_fd = false;
    DeviceDescriptor desc{};
    EvdevDecoder     dec{};
    uint32_t         reads = 0, events = 0, resyncs = 0;

    [[nodiscard]] bool is_open() const noexcept { return fd >= 0; }

    // Opens a real node and classifies it from its capabilities.
    bool open_path(const char* path) noexcept {
        close();
        const int f = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (f < 0) return false;
        fd = f;
        owns_fd = true;
        query_identity();
        return true;
    }

    // Adopts an fd that already delivers struct input_event (tests, a fd passed
    // by a launcher / Steam). The caller supplies role, faces and ranges.
    void attach_fd(int f, EvdevRole role, FaceLabels faces, bool take_ownership) noexcept {
        close();
        fd = f;
        owns_fd = take_ownership;
        dec.configure(role, faces);
        const int fl = ::fcntl(fd, F_GETFL, 0);
        if (fl >= 0) (void)::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }

    void close() noexcept {
        if (fd >= 0 && owns_fd) ::close(fd);
        fd = -1;
        owns_fd = false;
    }

    // Drains every queued event without blocking. Returns frames completed.
    int pump() noexcept {
        if (fd < 0) return 0;
        int frames = 0;
        struct input_event buf[64];
        for (;;) {
            const ssize_t got = ::read(fd, buf, sizeof buf);
            if (got <= 0) break;                     // EAGAIN, EOF or error: done for this tick
            ++reads;
            const size_t n = static_cast<size_t>(got) / sizeof(struct input_event);
            for (size_t i = 0; i < n; ++i) {
                ++events;
                const EvdevEvent e{buf[i].type, buf[i].code, buf[i].value};
                if (dec.feed(e)) ++frames;
                if (dec.needs_resync) { resync(); ++frames; }
            }
            if (static_cast<size_t>(got) < sizeof buf) break;
        }
        return frames;
    }

private:
    static bool test_bit(const unsigned long* bits, unsigned bit) noexcept {
        constexpr unsigned kBits = sizeof(unsigned long) * 8u;
        return (bits[bit / kBits] >> (bit % kBits)) & 1ul;
    }

    void query_identity() noexcept {
        struct input_id id{};
        if (::ioctl(fd, EVIOCGID, &id) == 0) {
            desc.vid = id.vendor;
            desc.pid = id.product;
            desc.bus = id.bustype == BUS_USB ? Bus::Usb
                     : id.bustype == BUS_BLUETOOTH ? Bus::Bluetooth
                     : id.bustype == BUS_VIRTUAL ? Bus::Virtual : Bus::Unknown;
        }
        char name[kNameLen] = {};
        if (::ioctl(fd, EVIOCGNAME(sizeof name - 1), name) >= 0) std::snprintf(desc.name, sizeof desc.name, "%s", name);

        constexpr unsigned kLongs = (KEY_MAX + 1 + sizeof(unsigned long) * 8 - 1) / (sizeof(unsigned long) * 8);
        unsigned long keybits[kLongs] = {};
        unsigned long absbits[(ABS_MAX + 1 + sizeof(unsigned long) * 8 - 1) / (sizeof(unsigned long) * 8)] = {};
        unsigned long relbits[(REL_MAX + 1 + sizeof(unsigned long) * 8 - 1) / (sizeof(unsigned long) * 8)] = {};
        (void)::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keybits), keybits);
        (void)::ioctl(fd, EVIOCGBIT(EV_ABS, sizeof absbits), absbits);
        (void)::ioctl(fd, EVIOCGBIT(EV_REL, sizeof relbits), relbits);

        EvdevRole role = EvdevRole::Gamepad;
        const bool has_pad_buttons = test_bit(keybits, BTN_SOUTH) || test_bit(keybits, BTN_GAMEPAD);
        const bool has_keys = test_bit(keybits, KEY_W) && test_bit(keybits, KEY_SPACE);
        const bool has_mouse = test_bit(relbits, REL_X) && test_bit(keybits, BTN_LEFT);
        const bool has_motion = test_bit(absbits, ABS_RX) && !has_pad_buttons && !test_bit(absbits, ABS_HAT0X);
        if (has_pad_buttons) role = EvdevRole::Gamepad;
        else if (has_keys || has_mouse) role = EvdevRole::KeyboardMouse;
        else if (has_motion) role = EvdevRole::Motion;
        // xpad (Microsoft VID) keeps the BTN_X/BTN_Y letter aliases
        const FaceLabels faces = desc.vid == 0x045E ? FaceLabels::XboxLetters : FaceLabels::Positional;
        dec.configure(role, faces);
        desc.hinted_kind = role == EvdevRole::KeyboardMouse ? DeviceKind::KeyboardMouse : DeviceKind::Unknown;

        for (unsigned code = 0; code < ev::kAbsCount; ++code) {
            if (!test_bit(absbits, code)) continue;
            struct input_absinfo ai{};
            if (::ioctl(fd, EVIOCGABS(code), &ai) == 0) {
                dec.set_abs(static_cast<uint16_t>(code), ai.minimum, ai.maximum, ai.flat, ai.resolution);
                dec.abs_value[code] = ai.value;
            }
        }
    }

    // SYN_DROPPED recovery: the queue overflowed, so re-read the full state.
    void resync() noexcept {
        ++resyncs;
        constexpr unsigned kLongs = (KEY_MAX + 1 + sizeof(unsigned long) * 8 - 1) / (sizeof(unsigned long) * 8);
        unsigned long keys[kLongs] = {};
        uint32_t pressed = 0;
        if (::ioctl(fd, EVIOCGKEY(sizeof keys), keys) >= 0) {
            for (unsigned code = BTN_MISC; code <= BTN_TRIGGER_HAPPY4 && code <= KEY_MAX; ++code) {
                if (!test_bit(keys, code)) continue;
                const int32_t idx = dec.gamepad_button_index(static_cast<uint16_t>(code));
                if (idx >= 0) pressed |= 1u << idx;
            }
        }
        int32_t values[ev::kAbsCount] = {};
        for (unsigned code = 0; code < ev::kAbsCount; ++code) {
            values[code] = dec.abs_value[code];
            if (!dec.abs[code].present) continue;
            struct input_absinfo ai{};
            if (::ioctl(fd, EVIOCGABS(code), &ai) == 0) values[code] = ai.value;
        }
        dec.resync(pressed, values, ev::kAbsCount);
    }
};

// ---------------------------------------------------------------------------
//  hidraw (DualSense family)
// ---------------------------------------------------------------------------
struct HidrawDevice {
    int              fd = -1;
    bool             owns_fd = false;
    DeviceDescriptor desc{};
    DualSenseSession session{};
    uint32_t         writes = 0, write_errors = 0;

    [[nodiscard]] bool is_open() const noexcept { return fd >= 0; }

    bool open_path(const char* path) noexcept {
        close();
        const int f = ::open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (f < 0) return false;
        fd = f;
        owns_fd = true;
        struct hidraw_devinfo info{};
        if (::ioctl(fd, HIDIOCGRAWINFO, &info) == 0) {
            desc.vid = static_cast<uint16_t>(info.vendor);
            desc.pid = static_cast<uint16_t>(info.product);
            desc.bus = info.bustype == BUS_USB ? Bus::Usb
                     : info.bustype == BUS_BLUETOOTH ? Bus::Bluetooth : Bus::Unknown;
        }
        char name[kNameLen] = {};
        if (::ioctl(fd, HIDIOCGRAWNAME(sizeof name - 1), name) >= 0) std::snprintf(desc.name, sizeof desc.name, "%s", name);
        session.reset(desc.bus, desc.pid == DUALSENSE_EDGE_PID);
        return true;
    }

    void attach_fd(int f, Bus bus, bool edge, bool take_ownership) noexcept {
        close();
        fd = f;
        owns_fd = take_ownership;
        session.reset(bus, edge);
        const int fl = ::fcntl(fd, F_GETFL, 0);
        if (fl >= 0) (void)::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }

    void close() noexcept {
        if (fd >= 0 && owns_fd) ::close(fd);
        fd = -1;
        owns_fd = false;
    }

    [[nodiscard]] bool is_dualsense() const noexcept {
        return desc.vid == SONY_VID && (desc.pid == DUALSENSE_PID || desc.pid == DUALSENSE_EDGE_PID);
    }

    // Bluetooth pads only send the full 0x31 report after the host reads the
    // calibration feature report (0x05). Harmless over USB.
    bool request_enhanced_reports() noexcept {
        if (fd < 0) return false;
        uint8_t buf[64] = {};
        buf[0] = 0x05;
        return ::ioctl(fd, HIDIOCGFEATURE(sizeof buf), buf) >= 0;
    }

    // Reads every queued report (hidraw returns exactly one report per read).
    int pump() noexcept {
        if (fd < 0) return 0;
        int good = 0;
        uint8_t buf[128];
        for (int guard = 0; guard < 256; ++guard) {
            const ssize_t got = ::read(fd, buf, sizeof buf);
            if (got <= 0) break;
            if (session.feed(buf, static_cast<size_t>(got)) == Decode::Ok) ++good;
        }
        return good;
    }

    // Builds and writes this frame's output report. Returns bytes written.
    int send_output(const ControllerState& st, ballistics::WeaponId left, ballistics::WeaponId right,
                    const HapticMix& mix) noexcept {
        if (fd < 0) return -1;
        const uint32_t n = session.build_output(st, left, right, mix);
        const ssize_t w = ::write(fd, session.last_out, n);
        if (w == static_cast<ssize_t>(n)) { ++writes; return static_cast<int>(w); }
        ++write_errors;
        return -1;
    }
};

// ---------------------------------------------------------------------------
//  enumeration: /dev/input/event* and /dev/hidraw*
// ---------------------------------------------------------------------------
struct Inventory {
    static constexpr uint32_t kMax = 16;
    EvdevDevice  evdev[kMax];
    HidrawDevice hidraw[kMax];
    uint32_t     evdev_count = 0, hidraw_count = 0;
    uint32_t     denied = 0;            // nodes that exist but we may not open (udev rule missing)

    void close_all() noexcept {
        for (uint32_t i = 0; i < evdev_count; ++i) evdev[i].close();
        for (uint32_t i = 0; i < hidraw_count; ++i) hidraw[i].close();
        evdev_count = hidraw_count = 0;
    }

    // Opens every readable input node. Sony pads are taken through hidraw (for
    // output) and their evdev gamepad node is skipped so the pad is not read twice.
    uint32_t scan(const char* input_dir = "/dev/input", const char* dev_dir = "/dev") noexcept {
        close_all();
        denied = 0;
        char path[512];
        if (DIR* d = ::opendir(dev_dir)) {
            while (const dirent* e = ::readdir(d)) {
                if (std::strncmp(e->d_name, "hidraw", 6) != 0 || hidraw_count >= kMax) continue;
                std::snprintf(path, sizeof path, "%s/%s", dev_dir, e->d_name);
                HidrawDevice& h = hidraw[hidraw_count];
                if (!h.open_path(path)) { if (errno == EACCES) ++denied; continue; }
                if (!h.is_dualsense()) { h.close(); continue; }
                (void)h.request_enhanced_reports();
                ++hidraw_count;
            }
            ::closedir(d);
        }
        if (DIR* d = ::opendir(input_dir)) {
            while (const dirent* e = ::readdir(d)) {
                if (std::strncmp(e->d_name, "event", 5) != 0 || evdev_count >= kMax) continue;
                std::snprintf(path, sizeof path, "%s/%s", input_dir, e->d_name);
                EvdevDevice& v = evdev[evdev_count];
                if (!v.open_path(path)) { if (errno == EACCES) ++denied; continue; }
                bool dup = false;
                for (uint32_t i = 0; i < hidraw_count; ++i)
                    if (hidraw[i].desc.vid == v.desc.vid && hidraw[i].desc.pid == v.desc.pid &&
                        v.dec.role != EvdevRole::KeyboardMouse) dup = true;
                if (dup) { v.close(); continue; }
                ++evdev_count;
            }
            ::closedir(d);
        }
        return evdev_count + hidraw_count;
    }
};

} // namespace gridfall::input::transport::linux_io

#endif // __linux__
