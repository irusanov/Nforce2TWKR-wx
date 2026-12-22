#ifndef FIDMETHOD_H
#define FIDMETHOD_H

// How the CPU tab changes the multiplier. The values are stored in the ini file.
enum FidMethod {
    FID_METHOD_AUTO = 0,        // BIOS SMI, then fidchg.sys
    FID_METHOD_SMI = 1,
    FID_METHOD_DRIVER = 2,
    FID_METHOD_COUNT            // 3 was the removed direct MSR write, it loads as Auto
};

#endif // FIDMETHOD_H
