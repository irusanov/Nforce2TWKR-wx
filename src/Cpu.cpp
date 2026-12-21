#include <math.h>
#include "Cpu.h"
#include "ols/OlsApiInitExt.h"
#include "Constants.h"
#include "ClockEstimate.h"
#include "../utils/CPUDetection.h"
#include "../utils/Utils.h"

Cpu::Cpu() {
    cpuInfo = cpu_info_t();
    fixedFid = false;

    // init() detects the nForce2 PLL device and builds the FSB/PLL table used by
    // GetNextPll/GetPrevPll (PLL slider and Auto Validation Bot).
    if (!pll.init()) {
        throw "Not a nForce2 chipset!";
    }
    InitSystemInfo();
}

Cpu::~Cpu() {
    // pll and qpc are members, they are destroyed automatically
}

string Cpu::GetCpuName() {
    string model = "";
    DWORD eax = 0, ebx = 0, ecx = 0, edx = 0;

    if(Cpuid(0x80000002, &eax, &ebx, &ecx, &edx))
        model = model + Utils::IntToStr(eax) + Utils::IntToStr(ebx) + Utils::IntToStr(ecx) + Utils::IntToStr(edx);

    if(Cpuid(0x80000003, &eax, &ebx, &ecx, &edx))
        model = model + Utils::IntToStr(eax) + Utils::IntToStr(ebx) + Utils::IntToStr(ecx) + Utils::IntToStr(edx);

    if(Cpuid(0x80000004, &eax, &ebx, &ecx, &edx))
        model = model + Utils::IntToStr(eax) + Utils::IntToStr(ebx) + Utils::IntToStr(ecx) + Utils::IntToStr(edx);

    return Utils::trim(model);
}

unsigned int Cpu::GetFID() {
    DWORD reg = 0;
    if (!ReadPciConfigDwordEx(0, 0xF0, &reg) || reg == 0xFFFFFFFF)
        return 0xFF; // never turn a failed read into a valid FID
    return reg >> 28;
}

void Cpu::RefreshPciFrequency() {
    timing_def_t def;
    unsigned int pciAddress, regValue, value;

    // Get current PCI bus frequency
    def = Utils::GetDefByName(chipsetTimingDefs, COUNT_OF(chipsetTimingDefs), "PCIFrequency");
    pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
    regValue = Utils::ReadPciReg(pciAddress);
    value = Utils::GetBits(regValue, def.offset, def.bits);

    cpuInfo.pciDiv = value & 0xff;
    cpuInfo.pciMul = value >> 8 & 0xff;

    // First write?
    if (cpuInfo.pciDiv != 0xf && cpuInfo.pciDiv != 0) {
        unsigned int newMul = (cpuInfo.pciMul * 0xf) / cpuInfo.pciDiv;
        cpuInfo.pciDiv = 0xf;
        cpuInfo.pciMul = newMul;

        WritePciFrequency(cpuInfo.pciMul << 8 | cpuInfo.pciDiv);
    }
}

void Cpu::WritePciFrequency(unsigned int value) {
    timing_def_t def;
    unsigned int pciAddress, regValue;

    def = Utils::GetDefByName(chipsetTimingDefs, COUNT_OF(chipsetTimingDefs), "PCIFrequency");
    pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
    regValue = Utils::ReadPciReg(pciAddress);

    regValue = Utils::SetBits(regValue, def.offset, def.bits, value);
    Utils::WritePciReg(pciAddress, regValue);
}

// Refresh frequency related parameters
void Cpu::RefreshClockEstimate() {
    unsigned long eax = 0, edx = 0;

    // Read current FSB
    bool confirmed = false;
    cpuInfo.fsbFromPll = pll.nforce2_fsb_read(0, &cpuInfo.pllActive, &confirmed);

    // Update current FID and VID
    if (Rdmsr(MSR_K7_FID_VID_STATUS, &eax, &edx)) {
        cpuInfo.currVid = Utils::GetBits(edx, 0, 5);
        cpuInfo.currFid = Utils::GetBits(eax, 0, 5);
    }

    cpuInfo.fid = GetFID();

    cpuInfo.hwcrLow = 0;
    cpuInfo.multi = 0;
    // Do not infer the CPU ratio from a stale chipset PLL and then use
    // that ratio to "measure" the very same bus. Only read fixed K7s.
    if (fixedFid && Rdmsr(MSR_K7_HWCR, &eax, &edx)) {
        cpuInfo.hwcrLow = eax;
        cpuInfo.multi = ClockEstimate::DesktopRatio(cpuInfo.model, eax);
    }
    cpuInfo.usedHwcr = cpuInfo.multi > 0;
    // A verified PLL and fixed desktop ratio give both clocks directly.
    // Avoid the 50 ms TSC sample, which can still reflect the boot rate.
    if (confirmed && cpuInfo.usedHwcr) {
        cpuInfo.fsb = Nforce2Pll::TableFsb(cpuInfo.fsbFromPll);
        cpuInfo.frequency = cpuInfo.fsb * cpuInfo.multi;
    } else {
        cpuInfo.frequency = qpc.MeasureCPUFrequency();
        if (!cpuInfo.usedHwcr)
            cpuInfo.multi = ClockEstimate::Multiplier(cpuInfo.frequency, cpuInfo.fsbFromPll,
                                                       cpuInfo.fid, fixedFid);
        cpuInfo.fsb = confirmed ? Nforce2Pll::TableFsb(cpuInfo.fsbFromPll)
                                : (cpuInfo.multi > 0 ? cpuInfo.frequency / cpuInfo.multi : 0);
    }
    targetFsb = cpuInfo.fsb;
}

void Cpu::RefreshCpuSpeed() {
    RefreshClockEstimate();
    timing_def_t def;
    unsigned int pciAddress, regValue, value;

    // Get FSB:DRAM ratio
    def = Utils::GetDefByName(timingDefs, COUNT_OF(timingDefs), "FsbDramRatio");
    pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
    regValue = Utils::ReadPciReg(pciAddress);
    value = Utils::GetBits(regValue, def.offset, def.bits);

    cpuInfo.fsbDiv = value & 0xf;
    cpuInfo.dramDiv = value >> 4 & 0xf;

    if (cpuInfo.fsbDiv > 0 && cpuInfo.dramDiv > 0) {
        cpuInfo.dram = cpuInfo.fsb * cpuInfo.dramDiv / cpuInfo.fsbDiv;
    }

    RefreshPciFrequency();
}

bool Cpu::InitSystemInfo() {
    unsigned long eax = 0, ebx = 0, ecx = 0, edx = 0;

    // Vendor string
    cpuInfo.vendor = "";
    if(Cpuid(0x00000000, &eax, &ebx, &ecx, &edx)) {
        cpuInfo.vendor = Utils::IntToStr(ebx) + Utils::IntToStr(edx) + Utils::IntToStr(ecx);
    }
    cpuInfo.isAmd = cpuInfo.vendor == "AuthenticAMD";

    // CPUID information
    if(Cpuid(0x00000001, &eax, &ebx, &ecx, &edx)) {
        cpuInfo.cpuid = eax;
        cpuInfo.stepping = eax & 0xf;
        cpuInfo.family = eax >> 8 & 0xf;
        cpuInfo.model = eax >> 4 & 0xf;
    } else {
        return false;
    }

    // Only prefer the chipset FID for fixed-ratio desktop K7s.
    fixedFid = cpuInfo.isAmd && cpuInfo.family == 6 &&
        Cpuid(0x80000000, &eax, &ebx, &ecx, &edx) &&
        (eax < 0x80000007 || (Cpuid(0x80000007, &eax, &ebx, &ecx, &edx) && !(edx & 2)));

    // Extended CPUID information
    if(Cpuid(0x80000001, &eax, &ebx, &ecx, &edx)) {
        cpuInfo.extFamily = eax >> 8 & 0xf;
        cpuInfo.extModel = eax >> 4 & 0xf;
        cpuInfo.MP = edx >> FEATURE_K7_ECC_BIT & 1;
    } else {
        return false;
    }

    // L1 Data cache
    if(Cpuid(0x80000005, &eax, &ebx, &ecx, &edx)) {
        cpuInfo.l1DataCache = (ecx >> 24 & 0xff);
        cpuInfo.l1InstCache = (edx >> 24 & 0xff);
        cpuInfo.l1Cache = cpuInfo.l1DataCache + cpuInfo.l1InstCache;
    }

    // L2 cache
    if(Cpuid(0x80000006, &eax, &ebx, &ecx, &edx)) {
        cpuInfo.l2Cache = (ecx >> 16 & 0xffff);
    }

    // Early Duron/Thunderbird report a wrong L2 size (AMD errata T13)
    cpuInfo.l2Cache = fix_k7_l2_cache(cpuInfo.isAmd, cpuInfo.family, cpuInfo.model, cpuInfo.stepping, cpuInfo.l2Cache);

    if(Rdmsr(MSR_K7_MANID, &eax, &edx)) {
        cpuInfo.manID.minorRev = Utils::GetBits(eax, 0, 4);
        cpuInfo.manID.majorRev = Utils::GetBits(eax, 4, 4);
        cpuInfo.manID.reticleSite = Utils::GetBits(eax, 8, 2);
    }

    // Read CPU FID and VID values
    if(Rdmsr(MSR_K7_FID_VID_STATUS, &eax, &edx)) {
        cpuInfo.currVid = Utils::GetBits(edx, 0, 5);
        cpuInfo.startVid = Utils::GetBits(edx, 8, 5);
        cpuInfo.maxVid = Utils::GetBits(edx, 16, 5);

        cpuInfo.currFid = Utils::GetBits(eax, 0, 5);
        cpuInfo.startFid = Utils::GetBits(eax, 8, 5);
        cpuInfo.maxFid = Utils::GetBits(eax, 16, 5);
    }

    cpuInfo.cpuName = GetCpuName();

    // Core name and revision
    cpuInfo.modelBits = decode_amd_model_string(cpuInfo.cpuName);
    k7_core_t core = identify_k7_core(cpuInfo.isAmd, cpuInfo.family, cpuInfo.model, cpuInfo.stepping,
                                      cpuInfo.l2Cache, cpuInfo.modelBits);
    cpuInfo.codeName = core.codeName;
    cpuInfo.revision = core.revision;
    cpuInfo.technology = core.technology;

    RefreshCpuSpeed();

    switch(cpuInfo.cpuid) {
    default:
        ;
    }

    return true;
}

const cpu_info_t& Cpu::GetCpuInfo() const {
    return cpuInfo;
}

const Nforce2Pll& Cpu::GetPll() const {
    return pll;
}
