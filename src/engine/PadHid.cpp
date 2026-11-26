#include "engine/PadHid.h"
#include <cfgmgr32.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <algorithm>
#include <cwctype>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")

namespace Wincast::Engine::Pad::Hid {

namespace {

struct Known { uint16_t vid, pid; Kind kind; };
const Known kKnown[] = {
    { 0x054C, 0x05C4, Kind::DualShock4 }, { 0x054C, 0x09CC, Kind::DualShock4 }, { 0x054C, 0x0BA0, Kind::DualShock4 },
    { 0x054C, 0x0CE6, Kind::DualSense },  { 0x054C, 0x0DF2, Kind::DualSense },
    { 0x057E, 0x2009, Kind::SwitchPro },
};

int16_t Clamp16(int v) { return static_cast<int16_t>(std::clamp(v, -32768, 32767)); }

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// The PlayStation layout (shared by DualShock 4 and DualSense): buttons0 = hat + face buttons, buttons1 =
// shoulders, Share / Create, Options, stick clicks; buttons2 = PS (and the DualSense Edge's back paddles)
uint32_t PlayStationButtons(uint8_t b0, uint8_t b1, uint8_t b2, bool edge) {
    uint32_t out = HatToDpad(b0 & 0x0F);
    if (b0 & 0x20) out |= A;      // Cross (bottom)
    if (b0 & 0x40) out |= B;      // Circle (right)
    if (b0 & 0x10) out |= X;      // Square (left)
    if (b0 & 0x80) out |= Y;      // Triangle (top)
    if (b1 & 0x01) out |= LB;
    if (b1 & 0x02) out |= RB;
    if (b1 & 0x10) out |= View;   // Share / Create
    if (b1 & 0x20) out |= Menu;   // Options
    if (b1 & 0x40) out |= L3;
    if (b1 & 0x80) out |= R3;
    if (b2 & 0x01) out |= Home;   // PS
    if (edge && (b2 & 0x40)) out |= P1;
    if (edge && (b2 & 0x80)) out |= P2;
    return out;
}

const uint32_t* CrcTable() {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    return table;
}

bool IsBluetoothPath(const std::wstring& path) {
    // the Bluetooth HID service class; USB paths have "vid_xxxx&pid_xxxx" instead
    return Lower(path).find(L"00001124-0000-1000-8000-00805f9b34fb") != std::wstring::npos;
}

bool PathIsKnownPad(const std::wstring& pathIn) {
    const std::wstring path = Lower(pathIn);
    for (const auto& k : kKnown) {
        wchar_t vid[8], pid[8];
        swprintf_s(vid, L"%04x", k.vid);
        swprintf_s(pid, L"%04x", k.pid);
        const bool vidOk = path.find(std::wstring(L"vid_") + vid) != std::wstring::npos || path.find(std::wstring(L"vid&0002") + vid) != std::wstring::npos;
        const bool pidOk = path.find(std::wstring(L"pid_") + pid) != std::wstring::npos || path.find(std::wstring(L"pid&") + pid) != std::wstring::npos;
        if (vidOk && pidOk) return true;
    }
    return false;
}

} // namespace

Kind KindFor(uint16_t vendor, uint16_t product) {
    for (const auto& k : kKnown) if (k.vid == vendor && k.pid == product) return k.kind;
    return Kind::None;
}

const wchar_t* KindName(Kind kind) {
    switch (kind) {
        case Kind::DualShock4: return L"DualShock 4";
        case Kind::DualSense: return L"DualSense";
        case Kind::SwitchPro: return L"Switch Pro controller";
        default: return L"Controller";
    }
}

uint32_t HatToDpad(int hat) {
    switch (hat) {
        case 0: return Up;
        case 1: return Up | Right;
        case 2: return Right;
        case 3: return Down | Right;
        case 4: return Down;
        case 5: return Down | Left;
        case 6: return Left;
        case 7: return Up | Left;
        default: return 0;
    }
}

int16_t Axis8(uint8_t v, bool flip) {
    const int centred = (static_cast<int>(v) - 128) * 256;
    return Clamp16(flip ? -centred - 1 : centred);
}

uint32_t Crc32(uint8_t seed, const uint8_t* data, size_t len) {
    const uint32_t* t = CrcTable();
    uint32_t c = 0xFFFFFFFFu;
    c = t[(c ^ seed) & 0xFF] ^ (c >> 8);
    for (size_t i = 0; i < len; ++i) c = t[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

Parsed ParseDualShock4(const uint8_t* d, size_t len) {
    Parsed p;
    if (!d || len < 10) return p;
    size_t o = 0;                                 // where the common part starts, minus one
    if (d[0] == 0x01) o = 0;                      // USB, or Bluetooth's short report
    else if (d[0] == 0x11 && len >= 12) o = 2;    // Bluetooth's full report: two extra bytes
    else return p;
    p.frame.lx = Axis8(d[o + 1], false);
    p.frame.ly = Axis8(d[o + 2], true);
    p.frame.rx = Axis8(d[o + 3], false);
    p.frame.ry = Axis8(d[o + 4], true);
    p.frame.buttons = PlayStationButtons(d[o + 5], d[o + 6], d[o + 7], false);
    p.frame.lt = d[o + 8];
    p.frame.rt = d[o + 9];
    if (len > o + 30) {
        const uint8_t st = d[o + 30];
        p.battery = std::min(100, (st & 0x0F) * 10);
        p.charging = (st & 0x10) && (st & 0x0F) < 11;
    }
    p.ok = true;
    return p;
}

Parsed ParseDualSense(const uint8_t* d, size_t len, bool bluetooth) {
    Parsed p;
    if (!d || len < 10) return p;
    if (d[0] == 0x01 && bluetooth) {
        // Bluetooth's short report (before the full one is switched on): the DualShock 4 layout
        p = ParseDualShock4(d, len);
        return p;
    }
    size_t o;
    if (d[0] == 0x01) o = 1;                         // USB: the common part right after the id
    else if (d[0] == 0x31 && len >= 12) o = 2;       // Bluetooth's full report: id, then a tag byte
    else return p;
    if (len < o + 11) return p;
    p.frame.lx = Axis8(d[o + 0], false);
    p.frame.ly = Axis8(d[o + 1], true);
    p.frame.rx = Axis8(d[o + 2], false);
    p.frame.ry = Axis8(d[o + 3], true);
    p.frame.lt = d[o + 4];
    p.frame.rt = d[o + 5];
    p.frame.buttons = PlayStationButtons(d[o + 7], d[o + 8], d[o + 9], false);
    if (len > o + 52) {
        const uint8_t st = d[o + 52];
        p.battery = std::min(100, (st & 0x0F) * 10 + 5);
        p.charging = ((st >> 4) & 0x0F) == 1;
    }
    p.ok = true;
    return p;
}

Parsed ParseSwitchPro(const uint8_t* d, size_t len, StickCentre& centre) {
    Parsed p;
    if (!d || len < 4) return p;
    if (d[0] == 0x3F) {
        // the simple report a Switch Pro sends over Bluetooth until asked for the full one
        const uint8_t b1 = d[1], b2 = d[2];
        uint32_t out = HatToDpad(d[3] & 0x0F);
        if (b1 & 0x01) out |= A;   // Nintendo B (bottom)
        if (b1 & 0x02) out |= B;   // Nintendo A (right)
        if (b1 & 0x04) out |= X;   // Nintendo Y (left)
        if (b1 & 0x08) out |= Y;   // Nintendo X (top)
        if (b1 & 0x10) out |= LB;
        if (b1 & 0x20) out |= RB;
        if (b2 & 0x01) out |= View;   // minus
        if (b2 & 0x02) out |= Menu;   // plus
        if (b2 & 0x04) out |= L3;
        if (b2 & 0x08) out |= R3;
        if (b2 & 0x10) out |= Home;
        p.frame.buttons = out;
        p.frame.lt = (b1 & 0x40) ? 255 : 0;   // ZL / ZR are buttons, not analog
        p.frame.rt = (b1 & 0x80) ? 255 : 0;
        if (len >= 12) {
            auto u16 = [&](size_t i) { return static_cast<int>(d[i] | (d[i + 1] << 8)); };
            p.frame.lx = Clamp16(u16(4) - 32768);
            p.frame.ly = Clamp16(32767 - u16(6));
            p.frame.rx = Clamp16(u16(8) - 32768);
            p.frame.ry = Clamp16(32767 - u16(10));
        }
        p.ok = true;
        return p;
    }
    if ((d[0] != 0x30 && d[0] != 0x21) || len < 12) return p;
    const uint8_t right = d[3], shared = d[4], left = d[5];
    uint32_t out = 0;
    if (right & 0x04) out |= A;    // Nintendo B (bottom)
    if (right & 0x08) out |= B;    // Nintendo A (right)
    if (right & 0x01) out |= X;    // Nintendo Y (left)
    if (right & 0x02) out |= Y;    // Nintendo X (top)
    if (right & 0x40) out |= RB;
    if (left & 0x40) out |= LB;
    if (shared & 0x01) out |= View;
    if (shared & 0x02) out |= Menu;
    if (shared & 0x04) out |= R3;
    if (shared & 0x08) out |= L3;
    if (shared & 0x10) out |= Home;
    if (left & 0x01) out |= Down;
    if (left & 0x02) out |= Up;
    if (left & 0x04) out |= Right;
    if (left & 0x08) out |= Left;
    p.frame.buttons = out;
    p.frame.lt = (left & 0x80) ? 255 : 0;
    p.frame.rt = (right & 0x80) ? 255 : 0;
    // 12-bit sticks, packed three bytes for two axes; up is the larger value
    const int lx = d[6] | ((d[7] & 0x0F) << 8), ly = (d[7] >> 4) | (d[8] << 4);
    const int rx = d[9] | ((d[10] & 0x0F) << 8), ry = (d[10] >> 4) | (d[11] << 4);
    if (!centre.known && out == 0) {
        // the first reading with nothing pressed: the sticks are at rest (a centre far off is ignored)
        auto ok = [](int v) { return std::abs(v - 2048) < 500; };
        centre.lx = ok(lx) ? lx : 2048;
        centre.ly = ok(ly) ? ly : 2048;
        centre.rx = ok(rx) ? rx : 2048;
        centre.ry = ok(ry) ? ry : 2048;
        centre.known = true;
    }
    auto axis = [](int v, int c) { return Clamp16((v - c) * 32767 / 1600); };
    p.frame.lx = axis(lx, centre.lx);
    p.frame.ly = axis(ly, centre.ly);
    p.frame.rx = axis(rx, centre.rx);
    p.frame.ry = axis(ry, centre.ry);
    const int level = (d[2] >> 5) & 0x07;   // 0..4 (empty .. full)
    p.battery = std::min(100, level * 25);
    p.charging = (d[2] & 0x10) != 0;
    p.ok = true;
    return p;
}

std::vector<uint8_t> DualSenseRumble(uint8_t low, uint8_t high, bool bluetooth, uint8_t seq) {
    if (!bluetooth) {
        std::vector<uint8_t> r(63, 0);
        r[0] = 0x02;
        r[1] = 0x03;    // compatible vibration, haptics select
        r[3] = high;    // right motor (light)
        r[4] = low;     // left motor (heavy)
        return r;
    }
    std::vector<uint8_t> r(78, 0);
    r[0] = 0x31;
    r[1] = static_cast<uint8_t>((seq & 0x0F) << 4);
    r[2] = 0x10;
    r[3] = 0x03;
    r[5] = high;
    r[6] = low;
    const uint32_t crc = Crc32(0xA2, r.data(), 74);
    r[74] = static_cast<uint8_t>(crc);
    r[75] = static_cast<uint8_t>(crc >> 8);
    r[76] = static_cast<uint8_t>(crc >> 16);
    r[77] = static_cast<uint8_t>(crc >> 24);
    return r;
}

std::vector<uint8_t> DualShock4Rumble(uint8_t low, uint8_t high) {
    std::vector<uint8_t> r(32, 0);
    r[0] = 0x05;
    r[1] = 0x01;    // rumble only (the light bar keeps its colour)
    r[4] = high;    // right motor (light)
    r[5] = low;     // left motor (heavy)
    return r;
}

std::vector<uint8_t> SwitchSubcommand(uint8_t counter, uint8_t command, const std::vector<uint8_t>& args) {
    std::vector<uint8_t> r(49, 0);
    r[0] = 0x01;
    r[1] = counter & 0x0F;
    const uint8_t neutral[8] = { 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40 };
    std::copy(std::begin(neutral), std::end(neutral), r.begin() + 2);
    r[10] = command;
    for (size_t i = 0; i < args.size() && 11 + i < r.size(); ++i) r[11 + i] = args[i];
    return r;
}

// ---- Windows I/O ----

std::vector<std::wstring> FindPads() {
    std::vector<std::wstring> out;
    GUID hid;
    HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &iface); ++i) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
        if (!size) continue;
        std::vector<uint8_t> buf(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, nullptr)) continue;
        const std::wstring path = detail->DevicePath;
        if (!PathIsKnownPad(path)) continue;
        // confirm with the device's own ids (opening with no access rights is enough for that)
        HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attr = { sizeof(attr) };
        if (HidD_GetAttributes(h, &attr) && KindFor(attr.VendorID, attr.ProductID) != Kind::None) out.push_back(path);
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

bool AnyPadPresent() {
    GUID hid;
    HidD_GetHidGuid(&hid);
    ULONG size = 0;
    if (CM_Get_Device_Interface_List_SizeW(&size, &hid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || size < 2) return false;
    std::vector<wchar_t> list(size);
    if (CM_Get_Device_Interface_ListW(&hid, nullptr, list.data(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return false;
    for (const wchar_t* p = list.data(); *p; p += wcslen(p) + 1) {
        if (PathIsKnownPad(p)) return true;
    }
    return false;
}

bool Device::Open(const std::wstring& path) {
    Close();
    m_handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (m_handle == INVALID_HANDLE_VALUE) {
        // another program holds it for writing: read only (no vibration)
        m_handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (m_handle == INVALID_HANDLE_VALUE) return false;
    }
    HIDD_ATTRIBUTES attr = { sizeof(attr) };
    PHIDP_PREPARSED_DATA pre = nullptr;
    HIDP_CAPS caps = {};
    if (!HidD_GetAttributes(m_handle, &attr) || !HidD_GetPreparsedData(m_handle, &pre)) { Close(); return false; }
    const bool capsOk = HidP_GetCaps(pre, &caps) == HIDP_STATUS_SUCCESS;
    HidD_FreePreparsedData(pre);
    m_kind = KindFor(attr.VendorID, attr.ProductID);
    if (!capsOk || m_kind == Kind::None || caps.InputReportByteLength == 0) { Close(); return false; }
    m_bluetooth = IsBluetoothPath(path);
    m_buf.assign(caps.InputReportByteLength, 0);
    m_outLen = caps.OutputReportByteLength;
    m_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_pending = false;
    m_last = Parsed{};
    m_centre = StickCentre{};
    m_switchFull = false;
    m_switchTries = 0;
    m_switchAskedAt = 0;

    // Bluetooth Sony pads send a short report until a feature report is read; then the full one with every field
    if (m_bluetooth && (m_kind == Kind::DualSense || m_kind == Kind::DualShock4) && caps.FeatureReportByteLength > 0) {
        std::vector<uint8_t> feature(caps.FeatureReportByteLength, 0);
        feature[0] = m_kind == Kind::DualSense ? 0x05 : 0x02;
        HidD_GetFeature(m_handle, feature.data(), static_cast<ULONG>(feature.size()));
    }
    if (m_kind == Kind::SwitchPro && !m_bluetooth) {
        // over USB: the handshake, then talk to it at full speed without its timeout
        for (uint8_t cmd : { uint8_t(0x02), uint8_t(0x03), uint8_t(0x02), uint8_t(0x04) }) Write({ 0x80, cmd });
    }
    return true;
}

void Device::Close() {
    if (m_handle != INVALID_HANDLE_VALUE) {
        CancelIo(m_handle);
        CloseHandle(m_handle);
    }
    if (m_event) CloseHandle(m_event);
    m_handle = INVALID_HANDLE_VALUE;
    m_event = nullptr;
    m_pending = false;
    m_kind = Kind::None;
}

void Device::Write(const std::vector<uint8_t>& reportIn) {
    if (m_handle == INVALID_HANDLE_VALUE || m_outLen == 0) return;
    std::vector<uint8_t> report = reportIn;
    if (report.size() < m_outLen) report.resize(m_outLen, 0);
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD written = 0;
    bool ok = WriteFile(m_handle, report.data(), static_cast<DWORD>(report.size()), &written, &ov) != FALSE;
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        // a short wait at most: output never holds up reading the pad
        ok = WaitForSingleObject(ov.hEvent, 30) == WAIT_OBJECT_0 && GetOverlappedResult(m_handle, &ov, &written, FALSE);
        if (!ok) CancelIoEx(m_handle, &ov);
    }
    if (!ok) HidD_SetOutputReport(m_handle, report.data(), static_cast<ULONG>(report.size()));
    if (ov.hEvent) CloseHandle(ov.hEvent);
}

void Device::Handle(const uint8_t* data, size_t len, uint64_t nowMs) {
    Parsed p;
    switch (m_kind) {
        case Kind::DualShock4: p = ParseDualShock4(data, len); break;
        case Kind::DualSense: p = ParseDualSense(data, len, m_bluetooth); break;
        case Kind::SwitchPro:
            p = ParseSwitchPro(data, len, m_centre);
            if (data[0] == 0x30) m_switchFull = true;
            break;
        default: break;
    }
    if (p.ok) m_last = p;
    (void)nowMs;
}

bool Device::Poll(Parsed& out, uint64_t nowMs) {
    if (m_handle == INVALID_HANDLE_VALUE) return false;
    // a Switch Pro is asked for its full report (and a player light) until it sends one
    if (m_kind == Kind::SwitchPro && !m_switchFull && m_switchTries < 4 && nowMs - m_switchAskedAt > 400) {
        Write(SwitchSubcommand(m_switchCounter++, 0x03, { 0x30 }));
        Write(SwitchSubcommand(m_switchCounter++, 0x30, { 0x01 }));
        Write(SwitchSubcommand(m_switchCounter++, 0x48, { 0x01 }));   // vibration on
        m_switchAskedAt = nowMs;
        ++m_switchTries;
    }
    for (int i = 0; i < 32; ++i) {
        if (!m_pending) {
            ResetEvent(m_event);
            m_ov = {};
            m_ov.hEvent = m_event;
            DWORD got = 0;
            if (ReadFile(m_handle, m_buf.data(), static_cast<DWORD>(m_buf.size()), &got, &m_ov)) {
                Handle(m_buf.data(), got, nowMs);
                continue;
            }
            if (GetLastError() != ERROR_IO_PENDING) { Close(); return false; }
            m_pending = true;
        }
        DWORD got = 0;
        if (GetOverlappedResult(m_handle, &m_ov, &got, FALSE)) {
            m_pending = false;
            Handle(m_buf.data(), got, nowMs);
            continue;
        }
        if (GetLastError() == ERROR_IO_INCOMPLETE) break;   // nothing more right now
        Close();                                             // the pad went away
        return false;
    }
    out = m_last;
    return true;
}

void Device::Rumble(uint8_t low, uint8_t high) {
    switch (m_kind) {
        case Kind::DualSense: Write(DualSenseRumble(low, high, m_bluetooth, m_seq++)); break;
        case Kind::DualShock4: if (!m_bluetooth) Write(DualShock4Rumble(low, high)); break;   // Bluetooth DS4: not yet
        default: break;   // Switch Pro HD rumble: not yet
    }
}

} // namespace Wincast::Engine::Pad::Hid
