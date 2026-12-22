#ifndef FIDSMI_H
#define FIDSMI_H

// Multiplier (FID) change through the BIOS SMI handler (modified nForce2 BIOS).
// The argument goes to the SMI data port, the command to the SMI command port,
// the answer is read back from the data port (command port + 1, see SmiPort.h). The handler masks interrupts, arms
// the chipset and writes the CPU MSR itself, so no MSR is written from here.
// Include ols/OlsApiInitExt.h (or define the port functions) before this header.

namespace FidSmi {

const BYTE COMMAND       = 0xB0;

const BYTE QUERY_CURRENT = 0x40;
const BYTE QUERY_MAX     = 0x41;
const BYTE QUERY_START   = 0x42;
const BYTE FORCE         = 0x80;    // run the change even if the FID is the current one

// For a CPU without FID control. Older handlers hang on every request above on such a
// CPU, but answer these two with BAD_REQUEST before they access an MSR.
const BYTE ATTEMPT       = 0x20;    // + FID, the handler catches the fault of the CPU
const BYTE CHECK_ATTEMPT = 0x50;    // no action, NO_FID_CONTROL if ATTEMPT is supported

const BYTE CPU_REFUSED   = 0xFB;    // attempt: the CPU faulted, nothing changed
const BYTE NO_FID_CONTROL = 0xFC;
const BYTE ADDRESS_BAD   = 0xFD;    // special cycle address not usable, nothing changed
const BYTE LAG_FAILED    = 0xFE;    // changed, but the chipset lag check failed
const BYTE BAD_REQUEST   = 0xFF;

inline bool IsFid(int value) {
    return value >= 0 && value <= 0x1F;
}

// Returns the answer byte, or -1 if a port access failed. The Ex functions are
// used because ReadIoPortByte returns 0 on failure, which is a valid FID.
inline int Call(WORD port, BYTE argument) {
    // Keep the port accesses together, the ports are shared with ACPI
    HANDLE thread = GetCurrentThread();
    int oldPriority = GetThreadPriority(thread);
    SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);

    BYTE answer = 0;
    bool ok = WriteIoPortByteEx(port + 1, argument) &&
              WriteIoPortByteEx(port, COMMAND) &&
              ReadIoPortByteEx(port + 1, &answer);

    if (oldPriority != THREAD_PRIORITY_ERROR_RETURN) {
        SetThreadPriority(thread, oldPriority);
    }
    return ok ? answer : -1;
}

// The handler is present if the maximum FID query returns a FID. Without it the
// data port still holds the query code.
inline bool Detect(WORD port, int& maxAnswer) {
    maxAnswer = Call(port, QUERY_MAX);
    return IsFid(maxAnswer);
}

inline int Switch(WORD port, int fid, bool force) {
    return Call(port, (BYTE)((fid & 0x1F) | (force ? FORCE : 0)));
}

enum AttemptSupport { Supported, HandlerTooOld, NoHandler, PortFailed };

inline AttemptSupport CheckAttempt(WORD port) {
    int answer = Call(port, CHECK_ATTEMPT);
    return answer < 0 ? PortFailed : answer == NO_FID_CONTROL ? Supported :
           answer == BAD_REQUEST ? HandlerTooOld : NoHandler;
}

inline int Attempt(WORD port, int fid, bool force) {
    return Call(port, (BYTE)(ATTEMPT | (fid & 0x1F) | (force ? FORCE : 0)));
}

} // namespace FidSmi

#endif // FIDSMI_H
