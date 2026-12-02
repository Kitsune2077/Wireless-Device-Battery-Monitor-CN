// KZZI K75 / K75 Pro on the Compx "BY" 2.4 GHz receiver 3554:FA09, and its wired USB device 258A:00CF.
//
// The receiver's 20-byte vendor collection (usage page FF02, usage 02) answers command 0x05 with a
// model code, like the AULA / MCHOSE keyboards on the same receiver.  The KZZI K75 Pro returns
//
//   13 05 01 00 0A 02 00 00 00 00 36 00 01 00 00 .. CRC
//
// i.e. model code 02 00 00 00 00 36 at bytes 5..10 (the same six-byte PSD the vendor driver keeps
// in Dev\00CF\KB.ini).  Unlike those keyboards it does not answer the 0x4A battery command, so the
// level is read from the 8-byte feature report 0x06 on the FF04:0002 collection instead:
//
//   06 00 02 64 64 64 35 15
//                   ^^ ^^
//                   |  +----- byte 7: a status/flag byte, not used here
//                   +-------- byte 6: battery, two decimal digits packed per nibble (0x35 = 35)
//
// The screen on the keyboard shows the same two-digit value: 0x35 -> 35 %.  A full pack reads
// 0x64 (100); 0 is treated as "no reading" so a sleeping/off keyboard is not shown as 0 %.
//
// Plugging the USB cable and moving the mode switch to OFF/wired enumerates the keyboard as
// 258A:00CF and takes the 2.4 GHz link down.  The receiver keeps returning the last level in the
// feature report (and stops answering the 0x05 model query), so the wired device's presence is
// used as "on the cable" and the receiver's cached level is shown with the charging icon.  The
// wired device's own 520-byte feature report is a screen/config channel; no battery field has been
// found in it, so it is only used as the cable-presence signal here.
//
// Read-only: GET_FEATURE 0x06 and the model query 0x05 are sent; nothing is written to the keyboard.
#include "drivers.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

constexpr USHORT kVid = 0x3554;
constexpr USHORT kPid = 0xFA09;
constexpr USHORT kWiredVid = 0x258A;
constexpr USHORT kWiredPid = 0x00CF;

// The last 2.4 GHz level: the receiver's feature report is cached while the wired device is active.
int g_lastLevel = -1;

// Model codes reported by command 0x05 (six bytes at reply[5]..reply[10]).
const BYTE kKzziModels[][6] = {
    { 0x02, 0x00, 0x00, 0x00, 0x00, 0x36 },  // KZZI K75 / K75 Pro 2.4 GHz (Dev\00CF)
};

BYTE Sum(const std::vector<BYTE>& b, size_t n) {
    unsigned s = 0;
    for (size_t i = 0; i < n; i++) s += b[i];
    return (BYTE)(s & 0xFF);
}

// Two decimal digits packed per nibble: 0x35 -> 35.  0x64 is the firmware's "full" value.
int BatteryFromByte(BYTE v) {
    if (v == 0x64) return 100;
    const int tens = (v >> 4) & 0x0F;
    const int ones = v & 0x0F;
    if (tens <= 9 && ones <= 9) {
        const int bcd = tens * 10 + ones;
        if (bcd >= 1 && bcd <= 100) return bcd;
    }
    if (v >= 1 && v <= 100) return v;
    return -1;
}

bool ConfirmKzziModel(const HidColl& c) {
    HidDev d;
    if (!d.Open(c)) return false;
    d.Flush();

    std::vector<BYTE> req(20, 0);
    req[0] = 0x13;
    req[1] = 0x05;
    req[2] = 0x01;
    req[19] = Sum(req, 19);
    if (!d.Write(req)) return false;

    const ULONGLONG end = GetTickCount64() + 1300;
    std::vector<BYTE> r;
    while (GetTickCount64() < end) {
        const ULONGLONG before = GetTickCount64();
        const int left = (int)(end - before);
        const int n = d.Read(r, left > 0 ? left : 1);
        if (n < 0 && GetTickCount64() - before + 20 < (ULONGLONG)left) return false;  // unplugged
        if (n < 20) continue;
        if (r[0] != 0x13 || (r[1] & 0x7F) != 0x05) continue;
        if (std::all_of(r.begin() + 4, r.begin() + 19, [](BYTE b) { return b == 0; })) continue;
        for (const auto& m : kKzziModels)
            if (std::memcmp(&r[5], m, 6) == 0) return true;
        return false;
    }
    return false;
}

}  // namespace

void PollKzzi(PollContext& ctx) {
    // 258A:00CF is the K75 in USB / wired mode (the mode switch at OFF).  Its presence means the
    // cable is connected and the keyboard is charging, even though the 2.4 GHz receiver stays
    // enumerated.  Claim it so the generic HID fallback cannot report a second, level-less entry.
    bool wired = false;
    for (const auto& c : ctx.colls) {
        if (c.vid == kWiredVid && c.pid == kWiredPid) {
            wired = true;
            break;
        }
    }
    if (wired) ctx.Claim(kWiredVid, kWiredPid);

    if (ctx.IsClaimed(kVid, kPid)) return;

    int level = -1;
    bool featureSeen = false;
    for (const HidColl* fc : ctx.Find(kVid, kPid, [](const HidColl& c) {
             return c.page() == 0xFF04 && c.usage() == 0x0002 && c.featLen() >= 8;
         })) {
        HidDev f;
        if (!f.OpenFeatureOnly(*fc)) continue;
        std::vector<BYTE> out;
        if (!f.GetFeature(0x06, out) || out.size() < 8 || out[0] != 0x06) continue;
        featureSeen = true;
        const int v = BatteryFromByte(out[6]);
        if (v >= 1 && v <= 100) level = v;
        break;
    }
    if (level >= 1) g_lastLevel = level;
    if (level < 1 && wired && g_lastLevel >= 1) level = g_lastLevel;  // receiver cache / last known

    // The feature layout is KZZI-like, but other keyboards share this receiver.  Confirm the
    // six-byte model code on the 20-byte collection before claiming it, unless the wired 258A:00CF
    // device already proves it is a KZZI K75.
    bool model = wired;
    if (!model) {
        for (const HidColl* vc : ctx.Find(kVid, kPid, [](const HidColl& c) {
                 return c.page() == 0xFF02 && c.usage() == 0x0002 && c.inLen() >= 20 && c.outLen() >= 20;
             })) {
            if (ConfirmKzziModel(*vc)) {
                model = true;
                break;
            }
        }
    }
    if (!model) return;
    if (!featureSeen && !wired) return;

    DeviceStatus s;
    s.key = L"kzzi:" + Hex4(kPid);
    s.name = L"KZZI K75";
    s.kind = DeviceKind::Keyboard;
    s.via = wired ? L"USB cable (charging)" : L"2.4 GHz receiver";
    s.percent = level >= 1 ? level : -1;
    s.charging = wired;
    s.graceSec = 1800;  // a sleeping keyboard / unplugged receiver keeps the last value
    ctx.Add(s, kVid, kPid);
}
