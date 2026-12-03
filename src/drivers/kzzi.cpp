// KZZI K75 / K75 Pro: only the USB "on the cable" state can be reported reliably.
//
// What the hardware exposes (all checked on a K75 Pro):
//  * 2.4 GHz receiver 3554:FA09, vendor collection FF02:0002.  It answers the 0x05 model query
//    (02 00 00 00 00 36) but not the BY 0x4A battery command.  The 8-byte feature report 0x06 on
//    FF04:0002 carries 06 00 02 64 64 64 35 15.  0x35 is 53 decimal; reading it as BCD is what
//    produced the earlier bogus 35 %.  It stayed 53 through charging while the keyboard's own
//    screen rose from 59 % to 64 %, and also after the receiver was unplugged and replugged, so it
//    is a fixed/cached field, not the live gauge (the vendor app prints it as 53 %, but it does not
//    follow the screen either).  Do not use it for a percentage.
//  * Wired USB device 258A:00CF exposes a 6-byte feature report and a 520-byte screen/config feature
//    report; neither has a readable live battery field.  The vendor app's GetPower request uses report
//    ID 0x31, which this device rejects.  The KZZI RGB Keyboard 2.6 app itself shows no battery for
//    the wired device; the keyboard's small screen is the only live display.
//  * 0x49 is a 35-packet key-matrix read (byte 2 = 0x23 is the packet count), 0x4B streams 255
//    14-byte packets of receiver config/8051 code (one-shot until the keyboard is power-cycled),
//    and 0x44/0x45 are LED settings.  Nothing returns the live percentage.
//
// Therefore this driver never invents a level.  While the wired 258A:00CF device is present it
// reports the keyboard as charging with an unknown level (percent -1); on 2.4 GHz alone the entry
// is hidden, because showing the receiver's cached 35 % would be wrong.
#include "drivers.h"

namespace {

constexpr USHORT kWiredVid = 0x258A;
constexpr USHORT kWiredPid = 0x00CF;

}  // namespace

void PollKzzi(PollContext& ctx) {
    bool wired = false;
    for (const auto& c : ctx.colls) {
        if (c.vid == kWiredVid && c.pid == kWiredPid) {
            wired = true;
            break;
        }
    }
    if (!wired) return;

    // Claim the wired device so the generic HID fallback cannot add a second, level-less row.
    DeviceStatus s;
    s.key = L"kzzi:" + Hex4(kWiredPid);
    s.name = L"KZZI K75";
    s.via = L"USB cable (charging)";
    s.kind = DeviceKind::Keyboard;
    s.percent = -1;  // live level is not exposed over HID
    s.charging = true;
    s.graceSec = 1800;
    ctx.Add(s, kWiredVid, kWiredPid);
}
