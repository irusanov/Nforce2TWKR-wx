#ifndef NF2_CLOCK_ESTIMATE_H
#define NF2_CLOCK_ESTIMATE_H

#include <cmath>
#include "Constants.h"

// Device 0, function 0, F0h[31:28] is a four-bit S2K code.
// Zero is a valid 11x. Code 3 can represent 12.5x or a higher ratio.
namespace ClockEstimate {
    // Desktop K7 HWCR is independent of the PLL readback. The high
    // multiplier bank uses different encodings from mobile FID_VID_STATUS.
    // Leave uncommon/reserved high-bank codes to the clock fallback.
    inline double DesktopRatio(unsigned model, unsigned hwcr) {
        if (model != 6 && model != 7 && model != 8 && model != 10) return 0;
        if (!hwcr || hwcr == 0xffffffffu) return 0;
        const unsigned code = (hwcr >> 24) & 15;
        if (!(hwcr & (1u << 19))) return fid_codes[code] / 10.0;
        if (code == 0 || code == 2 || code == 15) return 0;
        return fid_codes[code + 16] / 10.0;
    }

    inline double Multiplier(double mhz, double bus, unsigned chipsetFid, bool fixedFid) {
        const double ratio = bus > 0 && mhz > 0 ? std::floor(mhz / bus * 2 + 0.5) / 2 : 0;
        const double estimate = ratio >= 3 && ratio <= 24 ? ratio : 0;
        if (chipsetFid >= 16) return estimate;
        const double decoded = fid_codes[chipsetFid] / 10.0;
        // Mobile FID transitions can leave the chipset reporting the startup
        // ratio. High multipliers cannot be resolved from four bits alone.
        if (estimate && (!fixedFid || chipsetFid == 3 || estimate > 12.5)) return estimate;
        if (mhz > 0 && (mhz / decoded < 50 || mhz / decoded > 351)) return estimate;
        return decoded;
    }

    inline double Slider(double measured, double raw, bool active, double tableClock) {
        // Keep the exact stepping-table key only when the PLL agrees with
        // the independently measured bus (allow clock and sampling drift).
        if (measured <= 0) return active ? tableClock : raw;
        if (active && std::fabs(tableClock - measured) <= measured * 0.01) return tableClock;
        return measured;
    }
}

#endif
