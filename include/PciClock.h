#pragma once
#include "ols/OlsApiInitExt.h"

// nForce2 D0F3:78h. Only an explicit slider change should program a new ratio.
namespace PciClock {
    inline bool Read(DWORD& value) {
        return ReadPciConfigDwordEx(3, 0x78, &value) && value != 0xffffffffu &&
               (value & 0xffff) != 0xffff && (value & 0xff) && (value & 0xff00);
    }

    // The slider uses a fixed divisor of 15. Round for display only.
    inline unsigned Position(unsigned mul, unsigned div) {
        return div ? (mul * 15 + div / 2) / div : 0;
    }

    inline bool Apply(unsigned original, unsigned target) {
        if (!target || target == original) return true;
        if (!original || target > 255) return false;
        DWORD reg = 0;
        if (!Read(reg) || Position((reg >> 8) & 255, reg & 255) != original) return false;
        return WritePciConfigDwordEx(3, 0x78, (reg & 0xffff0000u) | (target << 8) | 15) != FALSE;
    }
}
