// Serial port enumeration, one implementation per platform.
//
// The channel implementations share termios between macOS and Linux, but
// enumeration differs on all three: Windows walks the SetupAPI port class,
// macOS asks IOKit for IOSerialBSDClient services, and Linux scans /dev plus
// sysfs. Keeping them in one file with a platform switch is clearer than three
// near-empty files.

#include "newisp/serial_channel.h"
#include "newisp/hid_channel.h"
#include "newisp/text.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

// ===========================================================================
//  Shared helpers
// ===========================================================================
namespace stcisp {
namespace {

    // Compare device names with embedded numbers ordered numerically, so COM9
    // precedes COM10 and ttyUSB2 precedes ttyUSB10. The CLI lists ports in this
    // order and users read it as a numbered list.
    bool DeviceLess(const std::string& x, const std::string& y)
    {
        size_t i = 0, j = 0;
        while (i < x.size() && j < y.size()) {
            const bool dx = std::isdigit((unsigned char)x[i]) != 0;
            const bool dy = std::isdigit((unsigned char)y[j]) != 0;
            if (dx && dy) {
                size_t si = i, sj = j;
                while (i < x.size() && std::isdigit((unsigned char)x[i])) ++i;
                while (j < y.size() && std::isdigit((unsigned char)y[j])) ++j;
                long nx = std::stol(x.substr(si, i - si));
                long ny = std::stol(y.substr(sj, j - sj));
                if (nx != ny) return nx < ny;
            }
            else {
                if (x[i] != y[j]) return x[i] < y[j];
                ++i; ++j;
            }
        }
        return x.size() < y.size();
    }

    void SortPorts(std::vector<SerialPortInfo>& ports)
    {
        std::sort(ports.begin(), ports.end(),
            [](const SerialPortInfo& a, const SerialPortInfo& b) {
                return DeviceLess(a.device, b.device);
            });
    }

} // namespace
} // namespace stcisp

// ===========================================================================
//  Windows
// ===========================================================================
#if defined(_WIN32)

// initguid.h makes DEFINE_DEVPROPKEY actually define its GUID in this
// translation unit instead of declaring it extern. It has to come before
// devpkey.h, and it is why DEVPKEY_Device_BusReportedDeviceDesc can be used
// below without relying on uuid.lib, which does not carry these keys on every
// SDK version.
#include <initguid.h>
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <devpropdef.h>   // DEVPROPKEY
#include <devpkey.h>      // DEVPKEY_Device_BusReportedDeviceDesc

namespace stcisp {
namespace {

    std::string ToUtf8(const wchar_t* w)
    {
        if (!w || !*w) return std::string();
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1) return std::string();
        std::string s((size_t)(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
        return s;
    }

    // Pull the "COM7" name out of a device instance ID / registry property.
    std::string ExtractComPort(HDEVINFO devInfo, SP_DEVINFO_DATA& devData)
    {
        // SPDRP_FRIENDLYNAME looks like "USB-SERIAL CH340 (COM7)"; the port name
        // is in the trailing parentheses.
        HKEY key = SetupDiOpenDevRegKey(devInfo, &devData, DICS_FLAG_GLOBAL,
            0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) return std::string();

        wchar_t buf[256] = { 0 };
        DWORD size = sizeof(buf);
        DWORD type = 0;
        LONG rc = RegQueryValueExW(key, L"PortName", nullptr, &type,
            reinterpret_cast<LPBYTE>(buf), &size);
        RegCloseKey(key);

        if (rc != ERROR_SUCCESS || type != REG_SZ) return std::string();
        return ToUtf8(buf);
    }

    std::wstring FriendlyNameW(HDEVINFO devInfo, SP_DEVINFO_DATA& devData)
    {
        wchar_t buf[512] = { 0 };
        if (SetupDiGetDeviceRegistryPropertyW(devInfo, &devData,
            SPDRP_FRIENDLYNAME, nullptr,
            reinterpret_cast<PBYTE>(buf), sizeof(buf), nullptr)) {
            return std::wstring(buf);
        }
        return std::wstring();
    }

    // The name the device itself reported to the USB stack, which is the name
    // the device's firmware chose -- "IAS Blaster", "STC USB Serial",
    // "Motorola 2in1 Programmer".
    //
    // This is what the user recognises. The friendly name above is not: for a
    // port on Microsoft's generic usbser.sys driver it is the driver's
    // localised "USB Serial Device (COM10)" on an English Windows and
    // "USB 串行设备 (COM10)" on a Chinese one, regardless of what is plugged
    // in. Devices with their own driver, such as a CH340, usually have the
    // product string folded into the friendly name already, so the two agree.
    //
    // DEVPKEY_Device_BusReportedDeviceDesc is the Vista-and-later home of the
    // USB iProduct string. It is normally also cached in the device's
    // DeviceDesc registry value, so that is the fallback for a machine where
    // the property query fails.
    std::wstring BusReportedNameW(HDEVINFO devInfo, SP_DEVINFO_DATA& devData)
    {
        DEVPROPTYPE type = 0;
        wchar_t buf[512] = { 0 };
        DWORD size = 0;
        if (SetupDiGetDevicePropertyW(devInfo, &devData,
            &DEVPKEY_Device_BusReportedDeviceDesc, &type,
            reinterpret_cast<PBYTE>(buf), sizeof(buf), &size, 0) &&
            type == DEVPROP_TYPE_STRING && buf[0] != L'\0') {
            return std::wstring(buf);
        }

        wchar_t desc[512] = { 0 };
        if (SetupDiGetDeviceRegistryPropertyW(devInfo, &devData,
            SPDRP_DEVICEDESC, nullptr,
            reinterpret_cast<PBYTE>(desc), sizeof(desc), nullptr)) {
            return std::wstring(desc);
        }
        return std::wstring();
    }

    // Case-insensitive substring test for ASCII-ish markers. Upper-cases as it
    // scans instead of building a lowercase copy, because the haystack is at
    // most a few hundred characters and this runs for every present port.
    bool ContainsNoCase(const std::wstring& haystack, const wchar_t* needle)
    {
        const size_t n = std::wcslen(needle);
        if (n == 0 || haystack.size() < n) return false;
        for (size_t i = 0; i + n <= haystack.size(); ++i) {
            size_t k = 0;
            for (; k < n; ++k) {
                wchar_t a = haystack[i + k];
                wchar_t b = needle[k];
                if (a >= L'a' && a <= L'z') a = (wchar_t)(a - L'a' + L'A');
                if (a != b) break;
            }
            if (k == n) return true;
        }
        return false;
    }

    // Is this port a Bluetooth serial link rather than a cable?
    //
    // Windows publishes every paired Bluetooth device's SPP (Serial Port
    // Profile) service as a COM port, so a notebook with a headset, a mouse or
    // a phone paired shows half a dozen ports that have nothing behind them
    // until the peer is in range. STC boards are always reached over a physical
    // USB or UART bridge, so those entries only clutter the list and -- worse --
    // make an automatic device selection see several candidates and give up
    // where exactly one real port exists.
    //
    // The signal is the device instance id: every Bluetooth port sits under a
    // BTH* enumerator, whether it comes from the Microsoft stack
    // ("BTHENUM\{...}\...") or a vendor one ("BTHMODEM\..."). The friendly name
    // is checked as well, for a port whose driver reported nothing useful in
    // its instance id; both spellings are tested so the filter works on an
    // English and on a Chinese Windows alike.
    bool IsBluetoothPort(HDEVINFO devInfo, SP_DEVINFO_DATA& devData,
        const std::wstring& friendlyName)
    {
        wchar_t instance[256] = { 0 };
        if (SetupDiGetDeviceInstanceIdW(devInfo, &devData, instance,
            (DWORD)(sizeof(instance) / sizeof(instance[0])), nullptr)) {
            if (ContainsNoCase(std::wstring(instance), L"BTH")) return true;
        }

        return ContainsNoCase(friendlyName, L"BLUETOOTH") ||
               ContainsNoCase(friendlyName, L"BTHENUM") ||
               ContainsNoCase(friendlyName, L"\u84DD\u7259");   // 蓝牙
    }

    // Vendor and product id from the device instance id.
    //
    // A USB port's instance id is "USB\VID_34BF&PID_FF09&MI_01\7&38123EBF&0&0001",
    // so both ids are in the second component. Non-USB ports (an on-board
    // 16550, or a virtual port) have no VID and leave both at zero, which is
    // what tells the caller not to look for a HID sibling.
    void ReadVidPid(HDEVINFO devInfo, SP_DEVINFO_DATA& devData,
        uint16_t& vid, uint16_t& pid)
    {
        vid = 0;
        pid = 0;

        wchar_t buf[256] = { 0 };
        if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, buf,
            (DWORD)(sizeof(buf) / sizeof(buf[0])), nullptr)) {
            return;
        }

        // Parse "VID_" + four hex digits and "PID_" + four hex digits. Using
        // swscanf would drag in the whole wide CRT for one conversion.
        const wchar_t* text = buf;
        for (; *text; ++text) {
            if (text[0] == L'V' && text[1] == L'I' && text[2] == L'D' &&
                text[3] == L'_') {
                unsigned value = 0;
                const wchar_t* p = text + 4;
                for (int i = 0; i < 4 && *p; ++i, ++p) {
                    wchar_t c = *p;
                    if (c >= L'0' && c <= L'9') value = value * 16 + (unsigned)(c - L'0');
                    else if (c >= L'a' && c <= L'f') value = value * 16 + (unsigned)(c - L'a' + 10);
                    else if (c >= L'A' && c <= L'F') value = value * 16 + (unsigned)(c - L'A' + 10);
                    else break;
                }
                vid = (uint16_t)value;
            }
            if (text[0] == L'P' && text[1] == L'I' && text[2] == L'D' &&
                text[3] == L'_') {
                unsigned value = 0;
                const wchar_t* p = text + 4;
                for (int i = 0; i < 4 && *p; ++i, ++p) {
                    wchar_t c = *p;
                    if (c >= L'0' && c <= L'9') value = value * 16 + (unsigned)(c - L'0');
                    else if (c >= L'a' && c <= L'f') value = value * 16 + (unsigned)(c - L'a' + 10);
                    else if (c >= L'A' && c <= L'F') value = value * 16 + (unsigned)(c - L'A' + 10);
                    else break;
                }
                pid = (uint16_t)value;
            }
        }
    }

} // namespace

    std::vector<SerialPortInfo> EnumerateSerialPorts()
    {
        std::vector<SerialPortInfo> result;

        HDEVINFO devInfo = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS,
            nullptr, nullptr, DIGCF_PRESENT);
        if (devInfo == INVALID_HANDLE_VALUE) return result;

        for (DWORD i = 0;; ++i) {
            SP_DEVINFO_DATA devData = {};
            devData.cbSize = sizeof(devData);
            if (!SetupDiEnumDeviceInfo(devInfo, i, &devData)) break;

            std::string port = ExtractComPort(devInfo, devData);
            if (port.empty()) continue;

            // Bluetooth SPP ports are skipped: see IsBluetoothPort. This only
            // shapes what is listed; an explicit --device COM5 still opens it.
            std::wstring friendly = FriendlyNameW(devInfo, devData);
            if (IsBluetoothPort(devInfo, devData, friendly)) continue;

            SerialPortInfo info;
            info.device = port;
            // portName stays the driver's own name for diagnostics; what the
            // user reads is the name the device reported, when it has one.
            info.portName = ToUtf8(friendly.c_str());
            const std::wstring reported = BusReportedNameW(devInfo, devData);
            info.displayName = reported.empty() ? info.portName
                                                : ToUtf8(reported.c_str());
            if (info.displayName.empty()) info.displayName = port;
            ReadVidPid(devInfo, devData, info.vid, info.pid);
            result.push_back(std::move(info));
        }

        SetupDiDestroyDeviceInfoList(devInfo);
        SortPorts(result);
        RefreshSerialPortIdentity(result);
        return result;
    }

} // namespace stcisp

// ===========================================================================
//  macOS
// ===========================================================================
#elif defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>

// The "main port" default was renamed in the macOS 12 SDK: what used to be
// kIOMasterPortDefault is now kIOMainPortDefault. Both refer to the same
// bootstrap port, and both names exist as deprecated aliases in the newer SDK,
// so pick whichever this SDK actually declares.
//
// This matters for older systems: a Mac VM is often a release or two behind,
// and using the new name against an old SDK is a compile error, while the old
// name against a new SDK is only a deprecation warning.
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED < 120000
#define NEWISP_IO_MAIN_PORT kIOMasterPortDefault
#else
#define NEWISP_IO_MAIN_PORT kIOMainPortDefault
#endif

namespace stcisp {
namespace {

    std::string CfToUtf8(CFStringRef s)
    {
        if (!s) return std::string();
        CFIndex len = CFStringGetLength(s);
        CFIndex max = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
        std::string out((size_t)max, '\0');
        if (!CFStringGetCString(s, &out[0], max, kCFStringEncodingUTF8))
            return std::string();
        out.resize(std::strlen(out.c_str()));
        return out;
    }

} // namespace

    std::vector<SerialPortInfo> EnumerateSerialPorts()
    {
        std::vector<SerialPortInfo> result;

        // Every POSIX tty that speaks the serial protocol is published as an
        // IOSerialBSDClient service.
        CFMutableDictionaryRef match = IOServiceMatching(kIOSerialBSDServiceValue);
        if (!match) return result;
        CFDictionarySetValue(match, CFSTR(kIOSerialBSDTypeKey),
            CFSTR(kIOSerialBSDAllTypes));

        io_iterator_t it = IO_OBJECT_NULL;
        if (IOServiceGetMatchingServices(NEWISP_IO_MAIN_PORT, match, &it) != KERN_SUCCESS)
            return result;

        io_object_t service;
        while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL) {
            // Prefer the stable /dev/cu.* (callout) path over /dev/tty.*:
            // opening tty.* blocks waiting for DCD, which a self-powered board
            // never asserts.
            CFTypeRef path = IORegistryEntryCreateCFProperty(service,
                CFSTR(kIOCalloutDeviceKey), kCFAllocatorDefault, 0);
            if (path) {
                SerialPortInfo info;
                info.device = CfToUtf8(static_cast<CFStringRef>(path));

                CFTypeRef name = IORegistryEntryCreateCFProperty(service,
                    CFSTR(kIOTTYDeviceKey), kCFAllocatorDefault, 0);
                info.displayName = name ? CfToUtf8(static_cast<CFStringRef>(name))
                                        : info.device;
                if (name) CFRelease(name);
                CFRelease(path);

                if (!info.device.empty()) result.push_back(std::move(info));
            }
            IOObjectRelease(service);
        }
        IOObjectRelease(it);

        SortPorts(result);
        return result;
    }

} // namespace stcisp

// ===========================================================================
//  Linux and other POSIX systems
// ===========================================================================
#else

#include <dirent.h>
#include <sys/stat.h>

namespace stcisp {
namespace {

    // Candidate device-name prefixes, in the order the vendor tools list them.
    // Only these are reported: scanning all of /dev would bury the real ports
    // under hundreds of unrelated entries.
    const char* const kPortPrefixes[] = {
        "ttyUSB",   // USB-serial bridges: CH340, CP2102, FT232, PL2303
        "ttyACM",   // USB CDC-ACM (some STC boards and debug probes)
        "ttyAMA",   // Raspberry Pi / SoC UART
        "ttyS",     // legacy 8250-style UART
        "ttyPS",    // Xilinx
        "ttySC",    // Renesas
        "rfcomm",   // Bluetooth serial
    };

    bool IsCandidate(const std::string& name)
    {
        for (const char* p : kPortPrefixes) {
            size_t n = std::strlen(p);
            if (name.compare(0, n, p) != 0) continue;
            // Require at least one digit after the prefix, so "ttyS" alone is
            // rejected but "ttyS0" is accepted.
            if (name.size() == n) return false;
            return std::isdigit((unsigned char)name[n]) != 0;
        }
        return false;
    }

    // /dev/ttyS0..ttyS31 mostly do not exist as real hardware, but the device
    // nodes are present on every PC. Reading the sysfs type tells us whether
    // the kernel bound a driver to it.
    bool IsUsableTty(const std::string& path, const std::string& name)
    {
        // Prefer the sysfs view when it exists.
        std::string sys = "/sys/class/tty/" + name + "/device";
        struct stat st;
        if (::stat(sys.c_str(), &st) == 0) return true;

        // No sysfs entry: fall back to "the node exists and is a character
        // device". This keeps the list working in containers and on systems
        // without sysfs mounted.
        if (::stat(path.c_str(), &st) != 0) return false;
        return S_ISCHR(st.st_mode);
    }

} // namespace

    std::vector<SerialPortInfo> EnumerateSerialPorts()
    {
        std::vector<SerialPortInfo> result;

        DIR* dir = ::opendir("/dev");
        if (!dir) return result;

        while (dirent* e = ::readdir(dir)) {
            std::string name = e->d_name;
            if (!IsCandidate(name)) continue;

            std::string path = "/dev/" + name;
            if (!IsUsableTty(path, name)) continue;

            SerialPortInfo info;
            info.device = path;
            info.displayName = name;
            result.push_back(std::move(info));
        }
        ::closedir(dir);

        SortPorts(result);
        return result;
    }

} // namespace stcisp

#endif

// ===========================================================================
//  USB product name, shared by the platform backends
// ===========================================================================
// A STC download board that exposes a USB-to-serial bridge presents two things
// on one USB device: the CDC-ACM port(s) under the generic usbser.sys driver
// and a HID interface whose product string is the name on the packaging
// ("STC USB Serial"). The port's own name is whatever usbser.sys calls it,
// which is localised and says nothing about the board, so the HID product
// string is the useful name.
//
// Only platforms with a HID backend can answer this. The function lives
// outside the per-platform #if so callers never need to know which case they
// were built for: on Windows it consults the HID device list, and elsewhere it
// returns immediately, leaving displayName alone.

namespace stcisp {

    void RefreshSerialPortIdentity(std::vector<SerialPortInfo>& ports)
    {
#if defined(_WIN32)
        // Every HID device from this vendor, so the port and the HID interface
        // can be matched on the vendor id alone. The product id differs by the
        // interface's intended use (FF09 is the bridge, 1001 is the ISP
        // interface), so matching on it would miss the case being fixed.
        std::vector<HidDeviceInfo> hid = EnumerateHidDevices(STC_HID_VID, 0);
        if (hid.empty()) return;

        for (SerialPortInfo& port : ports) {
            if (port.vid == 0) continue;   // not a USB device

            // The name the device itself reported is authoritative: it comes
            // from the firmware, it is what the manufacturer called the board,
            // and it is the only name a port behind Microsoft's generic usbser
            // driver ever gets. The HID sibling is only a fallback for a port
            // that reported nothing.
            if (!port.displayName.empty() && port.displayName != port.device) continue;

            for (const HidDeviceInfo& d : hid) {
                if (d.vid != port.vid) continue;
                if (d.displayName.empty()) continue;

                // "STC USB Serial" + " (COM12)": the form the WinUI build
                // shows in its device list, and the one a user compares
                // against Device Manager.
                port.displayName = d.displayName + " (" + port.device + ")";
                break;
            }
        }
#else
        (void)ports;
#endif
    }

} // namespace stcisp
