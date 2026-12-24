#ifndef CPU_H
#define CPU_H

#include "Types.h"
#include "../utils/Nforce2Pll.h"
#include "../utils/QueryPerformance.h"

class Cpu {
public:
    Cpu();
    virtual ~Cpu();
    const cpu_info_t& GetCpuInfo() const;
    const Nforce2Pll& GetPll() const;
    void RefreshPciFrequency();
    void RefreshCpuSpeed();
    void RefreshClockEstimate();
    void SetFidOpened(bool opened);
    void SetDriverFid(int fid);

protected:
    cpu_info_t cpuInfo;
    Nforce2Pll pll;
    QueryPerformance qpc;
    double targetFsb;

private:
    bool fixedFid;
    bool fidControl;        // the CPU has the FID/VID MSRs
    bool fidOpened;         // a locked CPU, but MobilDebug bit 4 has opened its FID/VID MSRs
    int driverFid;          // FID reported by fidchg.sys on a locked CPU, -1 if unknown
    bool InitSystemInfo();
    string GetCpuName();
    static unsigned int GetFID();
};

#endif // CPU_H
