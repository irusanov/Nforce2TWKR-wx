#include "Atxp1.h"
#include "ols/OlsApiInitExt.h"

// nForce2 SMBus (i2c-nforce2.c)
#define PCI_VENDOR_ID_NVIDIA_            0x10DE
#define PCI_DEVICE_ID_NFORCE2_SMBUS      0x0064
#define PCI_DEVICE_ID_NFORCE2S_SMBUS     0x0084     // nForce2 Ultra 400

#define NFORCE_PCI_SMB1                  0x50
#define NFORCE_PCI_SMB2                  0x54

#define NVIDIA_SMB_PRTCL                 0x00
#define NVIDIA_SMB_STS                   0x01
#define NVIDIA_SMB_ADDR                  0x02
#define NVIDIA_SMB_CMD                   0x03
#define NVIDIA_SMB_DATA                  0x04

#define NVIDIA_SMB_STS_DONE              0x80
#define NVIDIA_SMB_STS_STATUS            0x1f

#define NVIDIA_SMB_PRTCL_WRITE           0x00
#define NVIDIA_SMB_PRTCL_READ            0x01
#define NVIDIA_SMB_PRTCL_BYTE_DATA       0x06

#define SMBUS_MAX_TIMEOUT                100

// ATXP1 (atxp1.c)
#define ATXP1_VID                        0x00
#define ATXP1_CVID                       0x01
#define ATXP1_VIDENA                     0x20
#define ATXP1_VIDMASK                    0x1f

static const BYTE atxp1Addresses[] = { 0x37, 0x4e };

Atxp1::Atxp1() : detection(NoController), present(false), smbusBase(0), address(0) {
}

int Atxp1::VidToMillivolts(int vid) {
    vid &= 0x1f;
    return vid == 0x1f ? 0 : 1850 - vid * 25;
}

bool Atxp1::Transaction(WORD base, BYTE addr, BYTE cmd, BYTE* data, bool read) {
    BYTE protocol = (read ? NVIDIA_SMB_PRTCL_READ : NVIDIA_SMB_PRTCL_WRITE) | NVIDIA_SMB_PRTCL_BYTE_DATA;

    WriteIoPortByte(base + NVIDIA_SMB_ADDR, (addr & 0x7f) << 1);
    WriteIoPortByte(base + NVIDIA_SMB_CMD, cmd);

    if (!read) {
        WriteIoPortByte(base + NVIDIA_SMB_DATA, *data);
    }

    WriteIoPortByte(base + NVIDIA_SMB_PRTCL, protocol);

    // Wait for completion
    BYTE status = 0;
    int timeout = 0;

    do {
        Sleep(1);
        status = ReadIoPortByte(base + NVIDIA_SMB_STS);
    } while (!status && timeout++ < SMBUS_MAX_TIMEOUT);

    if (timeout > SMBUS_MAX_TIMEOUT) {
        return false;
    }

    if (!(status & NVIDIA_SMB_STS_DONE) || (status & NVIDIA_SMB_STS_STATUS)) {
        return false;
    }

    if (read) {
        *data = ReadIoPortByte(base + NVIDIA_SMB_DATA);
    }

    return true;
}

bool Atxp1::ReadByteData(WORD base, BYTE addr, BYTE cmd, BYTE* value) {
    return Transaction(base, addr, cmd, value, true);
}

bool Atxp1::WriteByteData(WORD base, BYTE addr, BYTE cmd, BYTE value) {
    return Transaction(base, addr, cmd, &value, false);
}

// The ATXP1 has no ID registers: vendor ID registers read as 0 and, as it doesn't
// ignore the address LSB, the non-existent registers 0x10/0x11 mirror register 0x00.
bool Atxp1::IsAtxp1(WORD base, BYTE addr) {
    static const BYTE zeroRegs[] = { 0x3e, 0x3f, 0xfe, 0xff };
    BYTE value;

    for (size_t i = 0; i < sizeof(zeroRegs); i++) {
        if (!ReadByteData(base, addr, zeroRegs[i], &value)) return false;
        detection = SignatureMismatch;
        if (value != 0) {
            return false;
        }
    }

    BYTE reg0, reg10, reg11;

    if (!ReadByteData(base, addr, 0x00, &reg0) ||
        !ReadByteData(base, addr, 0x10, &reg10) ||
        !ReadByteData(base, addr, 0x11, &reg11)) {
        return false;
    }

    return reg10 == reg0 && reg11 == reg0;
}

bool Atxp1::Detect() {
    static const WORD deviceIds[] = { PCI_DEVICE_ID_NFORCE2_SMBUS, PCI_DEVICE_ID_NFORCE2S_SMBUS };
    static const BYTE smbRegs[] = { NFORCE_PCI_SMB1, NFORCE_PCI_SMB2 };

    detection = NoController;
    present = false;
    smbusBase = 0;
    address = 0;

    for (size_t d = 0; d < sizeof(deviceIds) / sizeof(deviceIds[0]); d++) {
        DWORD pciAddress = FindPciDeviceById(PCI_VENDOR_ID_NVIDIA_, deviceIds[d], 0);

        if (pciAddress == 0xFFFFFFFF) {
            continue;
        }

        if (detection == NoController) detection = NoBase;
        for (size_t r = 0; r < sizeof(smbRegs); r++) {
            WORD iobase = 0;

            if (!ReadPciConfigWordEx(pciAddress, smbRegs[r], &iobase)) {
                continue;
            }

            WORD base = iobase & ~0x3;  // PCI_BASE_ADDRESS_IO_MASK

            if (base == 0 || iobase == 0xffff || base > 0xfffb) {
                continue;
            }

            if (detection == NoBase) detection = NoResponse;
            for (size_t a = 0; a < sizeof(atxp1Addresses); a++) {
                if (IsAtxp1(base, atxp1Addresses[a])) {
                    detection = Detected;
                    present = true;
                    smbusBase = base;
                    address = atxp1Addresses[a];
                    return true;
                }
            }
        }
    }

    return false;
}

int Atxp1::ReadCpuVid() {
    BYTE value;

    if (!present || !ReadByteData(smbusBase, address, ATXP1_CVID, &value)) {
        return ATXP1_NO_VID;
    }

    return value & ATXP1_VIDMASK;
}

int Atxp1::ReadCurrentVid(bool* overrideEnabled) {
    BYTE value;

    if (!present || !ReadByteData(smbusBase, address, ATXP1_VID, &value)) {
        return ATXP1_NO_VID;
    }

    bool enabled = (value & ATXP1_VIDENA) != 0;

    if (overrideEnabled != NULL) {
        *overrideEnabled = enabled;
    }

    // Override disabled: the CPU VID pins are used
    return enabled ? (value & ATXP1_VIDMASK) : ReadCpuVid();
}

bool Atxp1::SetVid(int vid) {
    if (!present || vid < 0 || vid > ATXP1_MAX_VID) {
        return false;
    }

    int cvid = ReadCurrentVid();

    if (cvid == ATXP1_NO_VID) {
        return false;
    }

    if (cvid == vid) {
        return true;
    }

    // Write every 25 mV step to increase stability (as the Linux driver does)
    if (cvid > vid) {
        for (; cvid >= vid; cvid--) {
            if (!WriteByteData(smbusBase, address, ATXP1_VID, cvid | ATXP1_VIDENA)) {
                return false;
            }
            Sleep(1);
        }
    } else {
        for (; cvid <= vid; cvid++) {
            if (!WriteByteData(smbusBase, address, ATXP1_VID, cvid | ATXP1_VIDENA)) {
                return false;
            }
            Sleep(1);
        }
    }

    return ReadCurrentVid() == vid;
}

bool Atxp1::RestoreCpuVid() {
    int cpuVid = ReadCpuVid();

    if (cpuVid == ATXP1_NO_VID || cpuVid > ATXP1_MAX_VID) {
        return false;
    }

    // Step to the CPU VID first, then hand control back to the CPU pins
    if (!SetVid(cpuVid)) {
        return false;
    }

    return WriteByteData(smbusBase, address, ATXP1_VID, cpuVid & ATXP1_VIDMASK);
}
