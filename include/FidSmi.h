#ifndef FIDSMI_H
#define FIDSMI_H

// Multiplier (FID) change through the BIOS SMI handler (modified nForce2 BIOS).
// The argument goes to the SMI data port, the command to the SMI command port,
// the answer is read back from the data port. The handler masks interrupts, arms
// the chipset and writes the CPU MSR itself, so no MSR is written from here.
// Include ols/OlsApiInitExt.h (or define the port functions) before this header.

namespace FidSmi {

const WORD PORT_COMMAND  = 0x442E;
const WORD PORT_DATA     = 0x442F;
const BYTE COMMAND       = 0xB0;

const BYTE QUERY_CURRENT = 0x40;
const BYTE QUERY_MAX     = 0x41;
const BYTE QUERY_START   = 0x42;
const BYTE FORCE         = 0x80;    // run the change even if the FID is the current one

const BYTE LAG_FAILED    = 0xFE;    // changed, but the chipset lag check failed
const BYTE BAD_REQUEST   = 0xFF;

inline bool IsFid(int value) {
    return value >= 0 && value <= 0x1F;
}

// Returns the answer byte, or -1 if a port access failed. The Ex functions are
// used because ReadIoPortByte returns 0 on failure, which is a valid FID.
inline int Call(BYTE argument) {
    // Keep the port accesses together, the ports are shared with ACPI
    HANDLE thread = GetCurrentThread();
    int oldPriority = GetThreadPriority(thread);
    SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);

    BYTE answer = 0;
    bool ok = WriteIoPortByteEx(PORT_DATA, argument) &&
              WriteIoPortByteEx(PORT_COMMAND, COMMAND) &&
              ReadIoPortByteEx(PORT_DATA, &answer);

    if (oldPriority != THREAD_PRIORITY_ERROR_RETURN) {
        SetThreadPriority(thread, oldPriority);
    }
    return ok ? answer : -1;
}

// The handler is present if the maximum FID query returns a FID. Without it the
// data port still holds the query code.
inline bool Detect(int& maxAnswer) {
    maxAnswer = Call(QUERY_MAX);
    return IsFid(maxAnswer);
}

inline int Switch(int fid, bool force) {
    return Call((BYTE)((fid & 0x1F) | (force ? FORCE : 0)));
}

} // namespace FidSmi

#endif // FIDSMI_H
