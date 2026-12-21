// SPDX-License-Identifier: GPL-2.0-only
/*
 * (C) 2004-2006  Sebastian Witt <se.witt@gmx.net>
 *
 *  Based upon reverse engineered information
 *
 *  BIG FAT DISCLAIMER: Work in progress code. Possibly *dangerous*
 *
 *  2021  Ivan Rusanov <ivan.b.rusanov@gmail.com>
 *  Partial port of the nforce2 linux driver
 *  https://github.com/torvalds/linux/blob/master/drivers/cpufreq/cpufreq-nforce2.c
 */
#include <math.h>
#include "Utils.h"
#include "Nforce2Pll.h"
// not compatible
#ifdef DEBUG_CONSOLE
#include <System.SysUtils.hpp>
#endif

using namespace std;

static unsigned long nforce2_dev = 0xFFFFFFFF;
static int lastAppliedPll;

// Only trust an active ratio that this session programmed successfully.
// The CPU timer can remain at the boot rate after changing the bus.
static bool matchesAppliedPll(DWORD raw) {
    return lastAppliedPll && (raw & 0xffff) == (DWORD)(lastAppliedPll & 0xffff);
}
map<double, int>possibleFsb;

#ifdef DEBUG_CONSOLE
String text = "";
static HANDLE handle;
#endif

Nforce2Pll::Nforce2Pll(void) {
    // possibleFsb = GenerateFsbTable();
#ifdef DEBUG_CONSOLE
    if(!handle) {
        AllocConsole();
        handle = GetStdHandle(STD_OUTPUT_HANDLE);
    }
#endif
}

bool Nforce2Pll::init() {
    lastAppliedPll = 0;
    nforce2_dev = FindPciDeviceById(PCI_VENDOR_ID_NVIDIA, PCI_DEVICE_ID_NVIDIA_NFORCE2, 0);

    possibleFsb = nforce2_gen_fsb_table();

#ifdef DEBUG_CONSOLE
    for(const auto&[k, v] : possibleFsb) {
        text = Format("%.2f: 0x%x", ARRAYOFCONST(((long double) k, v))) + "\n";
        WriteConsole(handle, text.c_str(), text.Length(), 0, 0);
    }
#endif

    if(nforce2_dev == 0xFFFFFFFF) {
#ifndef _DEBUG
        return false;
#endif
    }
    return true;
}

/**
 * nforce2_calc_fsb - calculate FSB
 * @pll: PLL value
 *
 *   Calculates FSB from PLL value
 */
double Nforce2Pll::nforce2_calc_fsb(int pll) {
    double mul, div;

    mul = (pll >> 8) & 0xff;
    div = pll & 0xff;

    if(div > 0)
        return ceil((25.0 * mul / div) * 100.0) / 100.0;

    return 0;
}

/**
 * nforce2_calc_pll - calculate PLL value
 * @fsb: FSB
 *
 *   Calculate PLL value for given FSB
 */
int Nforce2Pll::nforce2_calc_pll(double fsb) {
    unsigned char xmul, xdiv;
    unsigned char mul = 0, div = 0;
    int tried = 0;
    int tfsb = round(fsb);

    /* Try to calculate multiplier and divider up to 4 times */
    while(((mul == 0) || (div == 0)) && (tried <= 3)) {
        for(xdiv = 2; xdiv <= 0x80; xdiv++)
            for(xmul = 0x1; xmul <= 0xfe; xmul++)
                if(nforce2_calc_fsb(NFORCE2_PLL(xmul, xdiv)) == tfsb + tried) {
                    mul = xmul;
                    div = xdiv;
                }
        tried++;
    }

    if((mul == 0) || (div == 0))
        return -1;

    return NFORCE2_PLL(mul, div);
}

/**
 * nforce2_write_pll - write PLL value to chipset
 * @pll: PLL value
 *
 *   Writes new FSB PLL value to chipset
 */
static bool nforce2_write_pll(int pll) {
    if (!WritePciConfigDwordEx(nforce2_dev, NFORCE2_PLLADR, 0)) return false;
    for (int i = 0; i < 64; ++i)
        if (!WritePciConfigDwordEx(nforce2_dev, NFORCE2_PLLREG, pll)) return false;
    return true;
}

/**
 * nforce2_fsb_read - Read FSB
 *
 *   Read FSB from chipset
 *   If bootfsb != 0, return FSB at boot-time
 */
double Nforce2Pll::nforce2_fsb_read(int bootfsb, bool* active, bool* confirmed) {
    if (confirmed) *confirmed = false;
    if (active) *active = false;
    BYTE enabled = 0;
    DWORD pll = 0;
    // The programmed clock is independent of the boot-frequency device.
    if (!bootfsb && nforce2_dev != 0xFFFFFFFF &&
        ReadPciConfigByteEx(nforce2_dev, NFORCE2_PLLENABLE, &enabled) && enabled != 0xff && (enabled & 1) &&
        ReadPciConfigDwordEx(nforce2_dev, NFORCE2_PLLREG, &pll) && pll != 0xFFFFFFFF) {
        double current = nforce2_calc_fsb(pll);
        if (current > 0) {
            if (active) *active = true;
            if (confirmed) *confirmed = matchesAppliedPll(pll);
            return current;
        }
    }

    DWORD sub5 = FindPciDeviceById(PCI_VENDOR_ID_NVIDIA, 0x01EF, 0);
    DWORD hz = 0;
    if (sub5 == 0xFFFFFFFF || !ReadPciConfigDwordEx(sub5, NFORCE2_BOOTFSB, &hz) || hz == 0xFFFFFFFF)
        return 0;
    // Retain whole-MHz boot values for the original integer stepping path.
    return active ? hz / 1000000.0 : static_cast<double>(hz / 1000000);
}

int Nforce2Pll::nforce2_set_fsb_pll(double tfsb, int tpll, double measured) {
    if (nforce2_dev == 0xFFFFFFFF || tpll <= 0 || GetPllFromFsb(tfsb) != tpll ||
        !(measured >= NFORCE2_MIN_FSB - 1 && measured <= NFORCE2_MAX_FSB + 1))
        return -1;

    BYTE enabled = 0;
    if (!ReadPciConfigByteEx(nforce2_dev, NFORCE2_PLLENABLE, &enabled) || enabled == 0xff)
        return -1;

    // An enabled PLL can still hold a stale BIOS value. Trust readback only
    // after our own complete write. Measured MHz already includes clock drift.
    DWORD raw = 0;
    if (lastAppliedPll && (enabled & 1) &&
        (!ReadPciConfigDwordEx(nforce2_dev, NFORCE2_PLLREG, &raw) || raw == 0xffffffff))
        return -1;
    const bool synced = (enabled & 1) && matchesAppliedPll(raw);
    double fsb = synced ? TableFsb(nforce2_calc_fsb(lastAppliedPll)) : measured;
    map<double, int>::iterator start = possibleFsb.lower_bound(fsb);
    if (start != possibleFsb.begin()) {
        map<double, int>::iterator prev = start;
        --prev;
        if (start == possibleFsb.end() || fsb - prev->first < start->first - fsb)
            start = prev;
    }

    lastAppliedPll = 0;
    bool ok = synced || nforce2_write_pll(start->second);
    if (ok && !(enabled & 1))
        ok = WritePciConfigByteEx(nforce2_dev, NFORCE2_PLLENABLE, enabled | 1);

    // Walk in corrected table units, even if stale readback matched the target.
    fsb = start->first;
    while (ok && fsb != tfsb) {
        const bool up = fsb < tfsb;
        pair<double, int> step = up ? GetNextPll(fsb) : GetPrevPll(fsb);
        if (!step.second || (up ? step.first >= tfsb : step.first <= tfsb))
            step = make_pair(tfsb, tpll);
        ok = nforce2_write_pll(step.second);
        fsb = step.first;
    }
    if (!WritePciConfigByteEx(nforce2_dev, NFORCE2_PLLADR, 0x40) || !ok) return -1;
    lastAppliedPll = tpll;
    return 0;
}

map<double, int>Nforce2Pll::nforce2_gen_fsb_table() {
    int xmul, xdiv;
    map<double, int>fsbMap;
    map<double, int>::iterator it;

    for(xdiv = 2; xdiv <= 0x80; xdiv++) {
        for(xmul = 0xf0; xmul <= 0xfe; xmul++) {
            int pll = NFORCE2_PLL(xmul, xdiv);
            double fsb = TableFsb(nforce2_calc_fsb(pll));

            if(fsb >= NFORCE2_MIN_FSB - 1 && fsb <= NFORCE2_MAX_FSB + 1) {
                it = fsbMap.find(fsb);

                if(it == fsbMap.end()) {
                    fsbMap.insert(pair<double, int> (fsb, pll));
                }
            }
        }
    }

    return fsbMap;
}

pair<double, int>Nforce2Pll::GetPrevPll(double fsb) {
    map<double, int>::reverse_iterator it;

    for(it = possibleFsb.rbegin(); it != possibleFsb.rend(); ++it) {
        if(fsb - it->first >= 0.05) {
#ifdef DEBUG_CONSOLE
            text = Format("Prev PLL: %.2f", ARRAYOFCONST(((long double) it->first))) + "\n";
            WriteConsole(handle, text.c_str(), text.Length(), 0, 0);
#endif
            return pair<double, int> (it->first, it->second);
        }
    }
    return pair<double, int> (0, 0);
}

pair<double, int>Nforce2Pll::GetNextPll(double fsb) {
    map<double, int>::iterator it;

    for(it = possibleFsb.begin(); it != possibleFsb.end(); it++) {
        if(it->first - fsb >= 0.05) {
#ifdef DEBUG_CONSOLE
            text = Format("Next PLL: %.2f", ARRAYOFCONST(((long double) it->first))) + "\n";
            WriteConsole(handle, text.c_str(), text.Length(), 0, 0);
#endif
            return pair<double, int> (it->first, it->second);
        }
    }

    return pair<double, int> (0, 0);
}

int Nforce2Pll::GetPllFromFsb(double fsb) {
    map<double, int>::iterator it;

    for(it = possibleFsb.begin(); it != possibleFsb.end(); it++) {
        if(it->first == fsb) {
            return it->second;
        }
    }

    return 0;
}

Nforce2Pll::~Nforce2Pll(void) {
    // nforce2_dev is a static variable, nothing to free
}
