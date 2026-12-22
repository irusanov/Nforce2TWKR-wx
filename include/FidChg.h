#ifndef FIDCHG_H
#define FIDCHG_H

// Request and reply layout of the external fidchg.sys driver, interface version 5
// (github.com/StaAVK/nf2-fidchg). The driver is not part of this program, the
// user puts fidchg.sys next to the exe.

#include <windows.h>
#include <winioctl.h>

namespace FidChg {

const DWORD INTERFACE_VERSION = 5;
const DWORD NFORCE2_ID        = 0x01E010DE;
const DWORD SGTC_MIN          = 0x1000;
const DWORD SGTC_MAX          = 0xFFFFF;
const int   MIN_RATIO         = 50;         // 5.0x, in fid_codes units

const DWORD ERROR_BELOW_MIN   = 6;
const DWORD ERROR_ABOVE_MAX   = 7;

const DWORD IOCTL_STATUS  = CTL_CODE(0x8001, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS);
const DWORD IOCTL_SET_FID = CTL_CODE(0x8001, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS);

#pragma pack(push, 4)
struct Status {
    DWORD interfaceVersion;
    DWORD armMode;              // 0 = the driver can't make a change
    DWORD cr4;
    DWORD armPhysLow, armPhysHigh;
    DWORD cpuidMax;
    DWORD vendorEbx, vendorEdx, vendorEcx;
    DWORD cpuidSignature;
    DWORD cpuidPower;           // CPUID 80000007h EDX, bit 1 = FID control
    DWORD fidVidLow, fidVidHigh;
    DWORD upperAddress;
    DWORD specialCycleBase;
    DWORD northbridgeId;
    DWORD northbridgeE0, northbridgeE4;
    DWORD lag;                  // not 0: southbridge writes are shifted, reset needed
};

struct SetRequest {
    DWORD interfaceVersion;
    DWORD fid;
    DWORD sgtc;
};

struct SetReply {
    DWORD error;                // 0 = the change was made
    DWORD northbridgeFid;
    DWORD sgtc;
    DWORD pageSlot;
    DWORD fidVidLow, fidVidHigh;
    DWORD northbridgeE0, northbridgeE4;
    DWORD lag;
    DWORD tscLow, tscHigh;
};
#pragma pack(pop)

static_assert(sizeof(Status) == 76 && sizeof(SetRequest) == 12 && sizeof(SetReply) == 44, "fidchg.sys layout");

inline int CurrentFid(DWORD fidVidLow) { return fidVidLow & 0x1F; }
inline int StartFid(DWORD fidVidLow)   { return fidVidLow >> 8 & 0x1F; }
inline int MaxFid(DWORD fidVidLow)     { return fidVidLow >> 16 & 0x1F; }

// Why the driver can't be used on this system, or NULL if it can
inline const char* Problem(const Status& s) {
    if (s.interfaceVersion != INTERFACE_VERSION) return "fidchg.sys has another interface version";
    if ((s.cpuidSignature >> 8 & 0xF) != 6 || !(s.cpuidPower & 2)) return "the CPU has no FID control (mobile K7 needed)";
    if (s.northbridgeId != NFORCE2_ID) return "the northbridge is not 10DE:01E0";
    if (s.armMode == 0) return "fidchg.sys can't reach its arm page (try /PAE in boot.ini)";
    return NULL;
}

inline const char* ErrorText(DWORD error) {
    static const char* const texts[] = {
        "done",
        "driver uses another interface version",
        "arm page unreachable",
        "northbridge is not 10DE:01E0",
        "MSR C0010104 invalid or changed",
        "MSR C0010103 invalid or changed",
        "fidchg.sys refuses multipliers below 5x, no change made",
        "fidchg.sys refuses multipliers above the CPU maximum, no change made",
        "this CPU can't change its multiplier",
        "SGTC value not accepted",
        "no room to map the arm page",
    };
    return error < sizeof(texts) / sizeof(texts[0]) ? texts[error] : "unrecognised driver answer";
}

inline DWORD Sgtc(int microseconds, int fsbMhz) {
    DWORD sgtc = (DWORD)microseconds * fsbMhz;
    return sgtc < SGTC_MIN ? SGTC_MIN : sgtc > SGTC_MAX ? SGTC_MAX : sgtc;
}

} // namespace FidChg

#endif // FIDCHG_H
