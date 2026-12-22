#ifndef FIDCONTROL_H
#define FIDCONTROL_H

// Include ols/OlsApiInitExt.h (or define Cpuid) before this header.

namespace FidControl {

// AMD family 6 with CPUID 80000007h EDX bit 1. Only these CPUs have the MSRs
// C0010041h and C0010042h. On a locked CPU an access faults, and inside the BIOS
// SMI handler that hangs the system, so this has to be checked before any SMI
// request, before fidchg.sys is loaded and before the MSRs are read.
inline bool Supported() {
    DWORD eax = 0, ebx = 0, ecx = 0, edx = 0;

    if (!Cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 1 ||
        ebx != 0x68747541 || edx != 0x69746E65 || ecx != 0x444D4163) return false;   // AuthenticAMD
    if (!Cpuid(1, &eax, &ebx, &ecx, &edx) || (eax >> 8 & 0xF) != 6) return false;
    if (!Cpuid(0x80000000, &eax, &ebx, &ecx, &edx) || eax < 0x80000007) return false;
    return Cpuid(0x80000007, &eax, &ebx, &ecx, &edx) && (edx & 2);
}

} // namespace FidControl

#endif // FIDCONTROL_H
