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

// Status::fidAccess, how the driver reaches the FID registers
const DWORD FID_NONE          = 0;
const DWORD FID_NATIVE        = 1;
const DWORD FID_DEBUG         = 2;          // locked CPU, opened through MobilDebug (C0011014h)

// Status::microcode, the update that makes a locked CPU report FID control until a reset
const DWORD UCODE_NONE        = 0;
const DWORD UCODE_LOADED      = 1;
const DWORD UCODE_NO_CORE     = 2;
const DWORD UCODE_BUSY        = 3;
const DWORD UCODE_FAILED      = 4;
const DWORD UCODE_OLD_DRIVER  = 0xFFFFFFFF; // set by CompleteStatus, not by the driver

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

    // Driver 1.1.0 and newer, CompleteStatus fills them in for 1.0.0
    DWORD fidAccess;
    DWORD maxFid;               // highest multiplier the driver accepts
    DWORD microcode;
};

const DWORD STATUS_SIZE_V1 = 76;            // up to lag, all that driver 1.0.0 returns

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

static_assert(sizeof(Status) == STATUS_SIZE_V1 + 12 && sizeof(SetRequest) == 12 && sizeof(SetReply) == 44, "fidchg.sys layout");

inline int CurrentFid(DWORD fidVidLow) { return fidVidLow & 0x1F; }
inline int StartFid(DWORD fidVidLow)   { return fidVidLow >> 8 & 0x1F; }
inline int MaxFid(DWORD fidVidLow)     { return fidVidLow >> 16 & 0x1F; }

// size: bytes returned by the driver. Returns false if that is not a complete status.
inline bool CompleteStatus(Status& s, DWORD size) {
    if (size >= sizeof(Status)) return true;
    if (size < STATUS_SIZE_V1) return false;
    s.fidAccess = (s.cpuidPower & 2) ? FID_NATIVE : FID_NONE;
    s.maxFid = MaxFid(s.fidVidLow);
    s.microcode = UCODE_OLD_DRIVER;
    return true;
}

// Why the driver can't be used on this system, or NULL if it can
inline const char* Problem(const Status& s) {
    if (s.interfaceVersion != INTERFACE_VERSION) return "fidchg.sys has another interface version";
    if ((s.cpuidSignature >> 8 & 0xF) != 6) return "not an AMD K7 CPU";
    if (s.fidAccess == FID_NONE) {
        return s.microcode == UCODE_OLD_DRIVER ? "a locked CPU needs fidchg.sys 1.1.0 or newer"
                                               : "fidchg.sys can't open the multiplier registers of this CPU";
    }
    if (s.northbridgeId != NFORCE2_ID) return "the northbridge is not 10DE:01E0";
    if (s.armMode == 0) return "fidchg.sys can't reach its arm page (try /PAE in boot.ini)";
    return NULL;
}

inline const char* MicrocodeText(DWORD microcode) {
    switch (microcode) {
    case UCODE_NONE:       return "not needed";
    case UCODE_LOADED:     return "loaded, the CPU reports FID control until a reset";
    case UCODE_NO_CORE:    return "none for this CPU core";
    case UCODE_BUSY:       return "not loaded, another update is active";
    case UCODE_FAILED:     return "not accepted by the CPU";
    case UCODE_OLD_DRIVER: return "not supported by this driver version";
    default:               return "unknown";
    }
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
        "the multiplier registers of this CPU are locked and don't open",
    };
    return error < sizeof(texts) / sizeof(texts[0]) ? texts[error] : "unrecognised driver answer";
}

inline DWORD Sgtc(int microseconds, int fsbMhz) {
    DWORD sgtc = (DWORD)microseconds * fsbMhz;
    return sgtc < SGTC_MIN ? SGTC_MIN : sgtc > SGTC_MAX ? SGTC_MAX : sgtc;
}

} // namespace FidChg

#endif // FIDCHG_H
