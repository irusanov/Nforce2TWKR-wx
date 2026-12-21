#ifndef ATXP1_H
#define ATXP1_H

// ATXP1 CPU voltage controller on the nForce2 SMBus.
//
// Used by many nForce2 boards (e.g. Abit NF7, DFI Lanparty/Infinity, Chaintech 7NJ,
// see 8rdavcore boards/controls.ini) to override the CPU VID pins.
//
// Based on the Linux drivers:
//   drivers/i2c/busses/i2c-nforce2.c  (SMBus access)
//   drivers/hwmon/atxp1.c             (ATXP1 registers, 25 mV stepping)
//   drivers/hwmon/hwmon-vid.c         (VRM 9.0 VID table used by K7)

#include <windows.h>

#define ATXP1_NO_VID            -1
#define ATXP1_MAX_VID           0x1E    // 1.100 V, 0x1F is "no CPU"

class Atxp1 {
public:
    enum Detection { NoController, NoBase, NoResponse, SignatureMismatch, Detected };
    Detection Status() const { return detection; }
    Atxp1();

    // Find the nForce2 SMBus and the ATXP1 on it. Safe to call more than once.
    bool Detect();

    bool IsPresent() const { return present; }
    WORD GetSmbusBase() const { return smbusBase; }
    BYTE GetAddress() const { return address; }

    // VID driven by the CPU pins (default voltage)
    int ReadCpuVid();

    // VID currently applied (override if enabled, CPU VID otherwise)
    int ReadCurrentVid(bool* overrideEnabled = NULL);

    // Change VID in 25 mV steps (like the Linux driver)
    bool SetVid(int vid);

    // Step back to the CPU VID and disable the override
    bool RestoreCpuVid();

    // VRM 9.0: 1.850 V - 25 mV * code, 0x1F = off
    static int VidToMillivolts(int vid);

private:
    Detection detection;
    bool present;
    WORD smbusBase;
    BYTE address;

    bool ReadByteData(WORD base, BYTE addr, BYTE cmd, BYTE* value);
    bool WriteByteData(WORD base, BYTE addr, BYTE cmd, BYTE value);
    bool Transaction(WORD base, BYTE addr, BYTE cmd, BYTE* data, bool read);
    bool IsAtxp1(WORD base, BYTE addr);
};

#endif // ATXP1_H
