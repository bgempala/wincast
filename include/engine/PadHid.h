#pragma once

// Controllers that aren't Xbox-style: Sony's DualShock 4 and DualSense, and Nintendo's Switch Pro controller (which
// many third-party pads copy in Bluetooth mode, the EvoFox Elite X2 Pro among them), read straight over HID with the
// report layouts the Linux drivers document (hid-playstation, hid-nintendo; written here from those descriptions).
// Their buttons are turned into the same XInput-style frame by position: the bottom face button is "A", the right
// one "B" and so on, so every layout and setting works the same on any pad. Parsers and report builders are pure
// (tested with sample bytes); Device does the Windows I/O without ever blocking the reading thread.

#include "engine/PadInput.h"
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::Pad::Hid {

enum class Kind { None, DualShock4, DualSense, SwitchPro };
Kind KindFor(uint16_t vendor, uint16_t product);
const wchar_t* KindName(Kind kind);   // "DualSense", "DualShock 4", "Switch Pro controller"

struct Parsed {
    bool ok = false;
    Frame frame;
    int battery = -1;       // 0..100, -1 unknown
    bool charging = false;
};

// One input report (with its report id first)
Parsed ParseDualSense(const uint8_t* data, size_t len, bool bluetooth);
Parsed ParseDualShock4(const uint8_t* data, size_t len);

// The Switch Pro's sticks are 12-bit with a centre that varies per pad: learned from the first readings at rest
struct StickCentre {
    bool known = false;
    int lx = 2048, ly = 2048, rx = 2048, ry = 2048;
};
Parsed ParseSwitchPro(const uint8_t* data, size_t len, StickCentre& centre);

// D-pad hat (0 = up, clockwise, 8 = none) -> Up / Right / Down / Left bits
uint32_t HatToDpad(int hat);
// 0..255 (128 = centre) -> XInput's -32768..32767; `flip` = the HID axis grows downward and must be turned over
int16_t Axis8(uint8_t v, bool flip);

// Output reports: rumble on the two motors (0..255). DualSense over Bluetooth carries a sequence number and CRC32.
std::vector<uint8_t> DualSenseRumble(uint8_t low, uint8_t high, bool bluetooth, uint8_t seq);
std::vector<uint8_t> DualShock4Rumble(uint8_t low, uint8_t high);
// CRC32 of `seed` followed by `data` (Sony's Bluetooth checksum: 0xA1 input, 0xA2 output, 0xA3 feature)
uint32_t Crc32(uint8_t seed, const uint8_t* data, size_t len);
// A Switch Pro subcommand (report 0x01) with neutral rumble
std::vector<uint8_t> SwitchSubcommand(uint8_t counter, uint8_t command, const std::vector<uint8_t>& args);

// ---- Windows I/O ----

// Device paths of the supported pads present now (enumerates HID devices; a few ms)
std::vector<std::wstring> FindPads();
// Cheap presence check from the device interface list (no device is opened)
bool AnyPadPresent();

class Device {
public:
    ~Device() { Close(); }
    bool Open(const std::wstring& path);
    void Close();
    bool IsOpen() const { return m_handle != INVALID_HANDLE_VALUE; }
    // Takes in every report waiting (never blocks). False when the pad is gone. `out` = the latest state.
    bool Poll(Parsed& out, uint64_t nowMs);
    void Rumble(uint8_t low, uint8_t high);
    Kind kind() const { return m_kind; }
    bool bluetooth() const { return m_bluetooth; }
private:
    void Handle(const uint8_t* data, size_t len, uint64_t nowMs);
    void Write(const std::vector<uint8_t>& report);
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    HANDLE m_event = nullptr;
    OVERLAPPED m_ov = {};
    bool m_pending = false;
    std::vector<uint8_t> m_buf;
    size_t m_outLen = 0;
    Kind m_kind = Kind::None;
    bool m_bluetooth = false;
    Parsed m_last;
    StickCentre m_centre;
    uint8_t m_seq = 0;
    uint8_t m_switchCounter = 0;
    int m_switchTries = 0;
    uint64_t m_switchAskedAt = 0;
    bool m_switchFull = false;
};

} // namespace Wincast::Engine::Pad::Hid
