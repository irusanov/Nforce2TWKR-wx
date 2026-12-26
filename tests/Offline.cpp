// Standalone offline regression test. Link only the three units under test
// and wxWidgets. All OLS callbacks below are local mocks.
#include "components/TAdvancedEdit.h"
#include "../utils/Nforce2Pll.h"
#include "../utils/Atxp1.h"
#include <cstdio>
#include <cstring>
#include <string>
#include "ClockEstimate.h"
#include "PciClock.h"
#include "Constants.h"
#include "FidMethod.h"

#define CHECK(x) do { if (!(x)) { printf("Failed at line %d\n", __LINE__); return 1; } } while (0)
static int mode;
static BYTE enabled;
static DWORD pll, pciReg;
static int clockWrites;
static bool readFailure;
static DWORD hostId;
static DWORD WINAPI findDevice(WORD, WORD id, BYTE) {
    if (id == 0x01e0) return 0;
    if (id == 0x01ef) return mode == 1 ? 5 : 0xffffffff;
    return mode >= 2 && id == 0x0064 ? 9 : 0xffffffff;
}
static BOOL WINAPI readByte(DWORD, DWORD, PBYTE value) { *value = enabled; return TRUE; }
static BOOL WINAPI readDword(DWORD device, DWORD offset, PDWORD value) {
    if (device == 3 && offset == 0x78) {
        *value = pciReg;
        return !readFailure;
    }
    if (hostId && offset == 0) { *value = hostId; return TRUE; }
    *value = offset == 0x48 ? 166666666 : pll;
    return TRUE;
}
static BOOL WINAPI readWord(DWORD, DWORD, PWORD value) { *value = mode == 2 ? 0xffff : 0x501; return TRUE; }
static BYTE WINAPI readPort(WORD port) {
    if (port == 0x501) return mode == 3 ? 0x81 : 0x80;
    return mode == 4 ? 1 : 0;
}
static void WINAPI writePort(WORD, BYTE) {}
_FindPciDeviceById FindPciDeviceById = findDevice;
_ReadPciConfigByteEx ReadPciConfigByteEx = readByte;
_ReadPciConfigDwordEx ReadPciConfigDwordEx = readDword;
_ReadPciConfigWordEx ReadPciConfigWordEx = readWord;
_ReadIoPortByte ReadIoPortByte = readPort;
_WriteIoPortByte WriteIoPortByte = writePort;

// BIOS SMI handler mock: 14x maximum (16h), 11x startup (00h)
static bool smiPresent, smiLag, portFailure;
static BYTE smiData, smiCurrent;
static int smiChanges, smiCommands;
static bool lockedCpu, oldHandler, hung, noDebugBits;
static BYTE smiDebug;                   // MobilDebug
static WORD smiPort = 0x442E;
static bool unstable;
static BOOL WINAPI readPortEx(WORD port, PBYTE value) {
    if (portFailure) return FALSE;
    *value = port == smiPort + 1 ? smiData : port == smiPort ? 0xA1 : 0xFF;
    if (unstable && port == smiPort) *value = ++smiCommands;
    return TRUE;
}
static BOOL WINAPI writePortEx(WORD port, BYTE value) {
    if (portFailure) return FALSE;
    if (port == smiPort + 1) { smiData = value; return TRUE; }
    if (port != smiPort || value != 0xB0) return FALSE;
    ++smiCommands;
    if (!smiPresent) return TRUE;
    const BYTE request = smiData & 0x7F;
    if (oldHandler && request >= 0x20 && !(smiData >= 0x40 && smiData <= 0x42)) { smiData = 0xFF; return TRUE; }
    if (smiData == 0x43 || (smiData & 0xC0) == 0xC0) {
        if (smiData & 0x80) {
            if (smiData & 0x21) { smiData = 0xFF; return TRUE; }
            if (!noDebugBits) smiDebug = smiData & 0x1E;
        }
        smiData = noDebugBits ? 0xFB : 0x60 | smiDebug;
        return TRUE;
    }
    if (lockedCpu) {
        if (oldHandler) hung = true;    // faults on the FID MSRs
        else smiData = (smiData & 0x60) == 0x20 ? 0xFB : 0xFC;
        return TRUE;
    }
    if (request >= 0x20 && request < 0x40) smiData &= 0x9F;     // a plain switch on this CPU
    if (smiData == 0x40) smiData = smiCurrent;
    else if (smiData == 0x41) smiData = 0x16;
    else if (smiData == 0x42) smiData = 0;
    else if (smiData & 0x60) smiData = 0xFF;
    else {
        BYTE fid = smiData & 0x1F;
        if (fid_codes[fid] > fid_codes[0x16]) fid = 0x16;
        if (fid != smiCurrent || (smiData & 0x80)) ++smiChanges;
        smiCurrent = fid;
        smiData = smiLag ? 0xFE : fid;
    }
    return TRUE;
}
_ReadIoPortByteEx ReadIoPortByteEx = readPortEx;
_WriteIoPortByteEx WriteIoPortByteEx = writePortEx;
#include "FidSmi.h"

// CPUID mock
static DWORD cpuVendor = 0x68747541, cpuSignature = 0x6A0, cpuMaxExtended = 0x80000008, cpuPower = 7;
static bool cpuidFailure;
static DWORD WINAPI readCpuid(DWORD index, PDWORD eax, PDWORD ebx, PDWORD ecx, PDWORD edx) {
    *eax = *ebx = *ecx = *edx = 0;
    if (cpuidFailure) return FALSE;
    if (index == 0) { *eax = 1; *ebx = cpuVendor; *edx = 0x69746E65; *ecx = 0x444D4163; }
    else if (index == 1) *eax = cpuSignature;
    else if (index == 0x80000000) *eax = cpuMaxExtended;
    else if (index == 0x80000007) *edx = cpuPower;
    return TRUE;
}
_Cpuid Cpuid = readCpuid;
#include "FidControl.h"
#include "SmiPort.h"
#include "FidChg.h"
#include "../utils/FidChgDriver.h"
#include <cstddef>

static std::vector<BYTE> MakeFadt(DWORD port) {
    std::vector<BYTE> t(116);
    memcpy(&t[0], "FACP", 4);
    t[4] = 116;
    for (int i = 0; i < 4; ++i) t[48 + i] = BYTE(port >> (8 * i));
    BYTE sum = 0;
    for (size_t i = 0; i < t.size(); ++i) sum += t[i];
    t[9] = BYTE(-sum);
    return t;
}
static WORD PortOf(const std::vector<BYTE>& t) { return SmiPort::FromFadt(&t[0], t.size()); }
static int writes, blocks, failures;
static DWORD history[1024];
static BOOL WINAPI writeByte(DWORD, DWORD reg, BYTE value) {
    if (reg == NFORCE2_PLLENABLE) enabled = value;
    return TRUE;
}
static BOOL WINAPI writeDword(DWORD device, DWORD reg, DWORD value) {
    if (device == 3 && reg == 0x78) {
        ++clockWrites;
        pciReg = value;
        return TRUE;
    }
    if (reg == NFORCE2_PLLADR) return value == 0;
    if (reg != NFORCE2_PLLREG || blocks >= 1024 || failures) return FALSE;
    if (writes++ % 64 == 0) history[blocks++] = value;
    pll = value;
    return TRUE;
}
_WritePciConfigByteEx WritePciConfigByteEx = writeByte;
_WritePciConfigDwordEx WritePciConfigDwordEx = writeDword;

class TestApp : public wxApp {};
wxIMPLEMENT_APP_NO_MAIN(TestApp);
int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    DWORD current = 0;
    pciReg = 0x1234400c; // 64/12, not the slider divisor
    for (int i = 0; i < 10; ++i) {
        CHECK(PciClock::Read(current));
        unsigned pos = PciClock::Position((current >> 8) & 255, current & 255);
        CHECK(pos == 80 && PciClock::Apply(pos, pos));
    }
    CHECK(clockWrites == 0 && pciReg == 0x1234400c);
    readFailure = true;
    CHECK(!PciClock::Read(current) && !PciClock::Apply(80, 81));
    readFailure = false;
    CHECK(!PciClock::Apply(79, 81) && !clockWrites);
    CHECK(PciClock::Apply(80, 81) && clockWrites == 1 && pciReg == 0x1234510f);
    pciReg = 0xffffffff;
    CHECK(!PciClock::Read(current) && !PciClock::Apply(81, 80));
    pciReg = 0x12344000;
    CHECK(!PciClock::Read(current) && clockWrites == 1);
    puts("PASS PCI clock refresh, unchanged Apply, explicit change and failed reads");
    const int doubled[32] = {
        22, 23, 24, 25, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
        6, 38, 8, 40, 26, 27, 28, 42, 30, 44, 32, 33, 34, 36, 46, 48 };
    for (int i = 0; i < 32; ++i) CHECK(fid_codes[i] == doubled[i] * 5);
    CHECK(FID_METHOD_COUNT == 3);   // a saved 3 (direct MSR write) is out of range, Auto
    CHECK(FidControl::Supported());
    cpuPower = 5;                   // locked: temperature sensor and VID only
    CHECK(!FidControl::Supported());
    cpuPower = 7;
    cpuMaxExtended = 0x80000006;    // the leaf does not exist, its data must not count
    CHECK(!FidControl::Supported());
    cpuMaxExtended = 0x80000008;
    cpuSignature = 0xF4A;
    CHECK(!FidControl::Supported());
    cpuSignature = 0x6A0;
    cpuVendor = 0x756E6547;
    CHECK(!FidControl::Supported());
    cpuVendor = 0x68747541;
    cpuidFailure = true;
    CHECK(!FidControl::Supported());
    cpuidFailure = false;
    CHECK(FidControl::Supported() && !smiCommands);
    puts("PASS FID control check for locked, old, other and unreadable CPUs");
    int answer = 0;
    CHECK(!FidSmi::Detect(smiPort, answer) && answer == 0x41);
    smiPresent = portFailure = true;
    CHECK(!FidSmi::Detect(smiPort, answer) && answer == -1);
    portFailure = false;
    CHECK(FidSmi::Detect(smiPort, answer) && answer == 0x16);
    CHECK(FidSmi::Call(smiPort, FidSmi::QUERY_START) == 0 && FidSmi::Call(smiPort, FidSmi::QUERY_CURRENT) == 0 && !smiChanges);
    CHECK(FidSmi::Switch(smiPort, 0x04, false) == 0x04 && smiChanges == 1);
    CHECK(FidSmi::Switch(smiPort, 0x04, false) == 0x04 && smiChanges == 1);
    CHECK(FidSmi::Switch(smiPort, 0x04, true) == 0x04 && smiChanges == 2);
    CHECK(FidSmi::Switch(smiPort, 0x18, false) == 0x16 && FidSmi::Call(smiPort, FidSmi::QUERY_CURRENT) == 0x16);
    smiLag = true;
    CHECK(FidSmi::Switch(smiPort, 0, false) == FidSmi::LAG_FAILED && FidSmi::Call(smiPort, FidSmi::QUERY_CURRENT) == 0);
    smiLag = false;
    lockedCpu = true;
    CHECK(FidSmi::CheckAttempt(smiPort) == FidSmi::Supported);
    CHECK(FidSmi::Attempt(smiPort, 0x16, false) == FidSmi::CPU_REFUSED && smiData == 0xFB);
    CHECK(FidSmi::Attempt(smiPort, 0, true) == FidSmi::CPU_REFUSED);
    CHECK(FidSmi::Call(smiPort, FidSmi::QUERY_CURRENT) == FidSmi::NO_FID_CONTROL);
    oldHandler = true;
    CHECK(FidSmi::CheckAttempt(smiPort) == FidSmi::HandlerTooOld);
    for (int i = 0; i < 32; ++i)
        CHECK(FidSmi::Attempt(smiPort, i, i & 1) == FidSmi::BAD_REQUEST);
    CHECK(!hung);
    FidSmi::Call(smiPort, FidSmi::QUERY_MAX);
    CHECK(hung);                        // the mock does catch what must not be sent
    smiPresent = false;
    CHECK(FidSmi::CheckAttempt(smiPort) == FidSmi::NoHandler);
    portFailure = true;
    CHECK(FidSmi::CheckAttempt(smiPort) == FidSmi::PortFailed);
    portFailure = oldHandler = lockedCpu = false;
    smiPresent = true;
    CHECK(FidSmi::Attempt(smiPort, 5, false) == 5 && smiCurrent == 5);
    puts("PASS attempts on a locked CPU with new, old and no handler");
    CHECK(FidSmi::ReadDebug(smiPort) == 0);
    CHECK(FidSmi::WriteDebug(smiPort, 0x08, 0x08) == 0x08 && smiDebug == 0x08);
    CHECK(FidSmi::WriteDebug(smiPort, 0x12, 0x02) == 0x0A && FidSmi::ReadDebug(smiPort) == 0x0A);
    CHECK(FidSmi::WriteDebug(smiPort, 0x08, 0) == 0x02);
    CHECK(FidSmi::WriteDebug(smiPort, 0xFF, 0xFF) == 0x1E);     // never a reserved bit
    noDebugBits = true;
    CHECK(FidSmi::ReadDebug(smiPort) == -1 && FidSmi::WriteDebug(smiPort, 0x08, 0) == -1 && smiDebug == 0x1E);
    noDebugBits = false;
    oldHandler = lockedCpu = true;
    hung = false;
    CHECK(FidSmi::ReadDebug(smiPort) == -1 && FidSmi::WriteDebug(smiPort, 0x08, 0) == -1 && !hung);
    oldHandler = lockedCpu = smiPresent = false;
    CHECK(FidSmi::ReadDebug(smiPort) == -1);                    // the port still holds the request
    portFailure = true;
    CHECK(FidSmi::ReadDebug(smiPort) == -1);
    portFailure = false;
    smiPresent = true;
    puts("PASS MobilDebug bits with new, old and no handler");
    smiPort = 0x142E;
    CHECK(FidSmi::Detect(smiPort, answer) && answer == 0x16);
    puts("PASS BIOS SMI multiplier detect, switch, force, clamp and lag failure");
    CHECK(PortOf(MakeFadt(0x442E)) == 0x442E && PortOf(MakeFadt(0x142E)) == 0x142E);
    CHECK(!PortOf(MakeFadt(0)) && !PortOf(MakeFadt(0xFFFF)) && !PortOf(MakeFadt(0x1442E)));
    std::vector<BYTE> fadt = MakeFadt(0x442E);
    CHECK(!SmiPort::FromFadt(&fadt[0], 100) && !SmiPort::FromFadt(&fadt[0], 20));
    fadt[60] ^= 1;
    CHECK(!PortOf(fadt));
    fadt = MakeFadt(0x442E);
    fadt[0] = 'X';
    fadt[9] += 'F' - 'X';
    CHECK(!PortOf(fadt));
    // A FADT stored like Windows stores it, below a test key of the current user
    const char* root = "Software\\Nforce2TWKR-offline-test";
    std::string leaf = std::string(root) + "\\OEM\\TABLE\\00000001";
    HKEY key;
    CHECK(RegCreateKeyExA(HKEY_CURRENT_USER, leaf.c_str(), 0, NULL, 0, KEY_WRITE, NULL, &key, NULL) == ERROR_SUCCESS);
    fadt = MakeFadt(0x142E);
    LONG stored = RegSetValueExA(key, "00000000", 0, REG_BINARY, &fadt[0], fadt.size());
    RegCloseKey(key);
    WORD found = SmiPort::FromRegistryKey(HKEY_CURRENT_USER, root, 3);
    while (leaf.size() >= strlen(root)) {
        RegDeleteKeyA(HKEY_CURRENT_USER, leaf.c_str());
        leaf.erase(leaf.rfind('\\'));
    }
    CHECK(stored == ERROR_SUCCESS && found == 0x142E);
    printf("SMI port of this PC from ACPI: %04Xh\n", SmiPort::FromAcpi());
    hostId = 0x01E010DE;
    smiCommands = 0;
    CHECK(SmiPort::FromProbe(false) == 0x142E);
    smiPort = 0x442E;
    CHECK(SmiPort::FromProbe(false) == 0x442E && !smiCommands);
    unstable = true;
    CHECK(!SmiPort::FromProbe(false));
    unstable = false;
    smiPort = 0x500;
    CHECK(!SmiPort::FromProbe(false));
    smiPort = 0x442E;
    hostId = 0x12341022;
    CHECK(!SmiPort::FromProbe(false));
    hostId = 0;
    CHECK(SmiPort::IsAmiName("A M I  - 6000626") && SmiPort::IsAmiName("AMIBIOS 08.00.09") && !SmiPort::IsAmiName("Nvidia - 42302e31"));
    CHECK(!SmiPort::IsAmiName("Phoenix - AwardBIOS v6.00PG") && !SmiPort::IsAmiName("") && !SmiPort::IsAmiName("BOSSKILLER(TM) Corp."));
    // AMI: any port on an nForce2 (4100h base on the K7NF2-RAID), and nothing is written while looking for it
    SmiPort::Source source;
    smiCommands = 0;
    hostId = 0x01E010DE;
    smiPort = 0x412E;
    CHECK(SmiPort::Choose(0x412E, true, source) == 0x412E && source == SmiPort::Acpi);
    CHECK(SmiPort::Choose(0, true, source) == 0x412E && source == SmiPort::Probe);
    CHECK(!SmiPort::Choose(0, false, source) && source == SmiPort::NotFound);
    smiPort = 0x442E;
    CHECK(SmiPort::Choose(0x442E, true, source) == 0x442E && source == SmiPort::Acpi);
    CHECK(SmiPort::Choose(0, true, source) == 0x442E && source == SmiPort::Probe);
    CHECK(SmiPort::Choose(0x442E, false, source) == 0x442E && source == SmiPort::Acpi);
    CHECK(SmiPort::Choose(0, false, source) == 0x442E && source == SmiPort::Probe && !smiCommands);
    hostId = 0x12341022;
    CHECK(!SmiPort::Choose(0x412E, true, source) && source == SmiPort::NotFound && !SmiPort::Choose(0, true, source));
    hostId = 0;
    puts("PASS SMI port from ACPI table and read-only probe");
    CHECK(FidChg::IOCTL_STATUS == 0x80016000 && FidChg::IOCTL_SET_FID == 0x8001A004);
    CHECK(sizeof(FidChg::Status) == 22 * 4 && FidChg::STATUS_SIZE_V1 == 19 * 4 && sizeof(FidChg::SetRequest) == 3 * 4 && sizeof(FidChg::SetReply) == 11 * 4);
    CHECK(offsetof(FidChg::Status, armMode) == 4 && offsetof(FidChg::Status, cpuidSignature) == 36);
    CHECK(offsetof(FidChg::Status, cpuidPower) == 40 && offsetof(FidChg::Status, fidVidLow) == 44);
    CHECK(offsetof(FidChg::Status, northbridgeId) == 60 && offsetof(FidChg::Status, lag) == 72);
    CHECK(offsetof(FidChg::Status, fidAccess) == 76 && offsetof(FidChg::Status, maxFid) == 80 && offsetof(FidChg::Status, microcode) == 84);
    CHECK(offsetof(FidChg::SetRequest, fid) == 4 && offsetof(FidChg::SetRequest, sgtc) == 8);
    CHECK(offsetof(FidChg::SetReply, fidVidLow) == 16 && offsetof(FidChg::SetReply, lag) == 32);
    FidChg::Status drv = {};
    CHECK(FidChg::Problem(drv));
    drv.interfaceVersion = 5;
    drv.armMode = 2;
    drv.cpuidSignature = 0x6A0;
    drv.cpuidPower = 7;
    drv.northbridgeId = 0x01E010DE;
    drv.fidVidLow = 0x001F0800;
    CHECK(!FidChg::CompleteStatus(drv, 72));
    CHECK(FidChg::CompleteStatus(drv, 76) && drv.fidAccess == FidChg::FID_NATIVE && drv.maxFid == 0x1F && drv.microcode == FidChg::UCODE_OLD_DRIVER);
    CHECK(!FidChg::Problem(drv));
    FidChg::Status locked = drv;            // driver 1.0.0 on a locked CPU
    locked.cpuidPower = 1;
    CHECK(FidChg::CompleteStatus(locked, 76) && strstr(FidChg::Problem(locked), "1.1.0"));
    locked.fidAccess = FidChg::FID_DEBUG;   // 1.1.0, opened
    locked.maxFid = 0x1F;
    locked.microcode = FidChg::UCODE_LOADED;
    CHECK(FidChg::CompleteStatus(locked, 88) && locked.fidAccess == FidChg::FID_DEBUG && !FidChg::Problem(locked));
    locked.fidAccess = FidChg::FID_NONE;    // 1.1.0, not opened
    locked.microcode = FidChg::UCODE_NONE;
    CHECK(strstr(FidChg::Problem(locked), "can't open"));
    CHECK(FidChg::CurrentFid(drv.fidVidLow) == 0 && FidChg::StartFid(drv.fidVidLow) == 8 && FidChg::MaxFid(drv.fidVidLow) == 0x1F);
    FidChg::Status wrong = drv; wrong.interfaceVersion = 4; CHECK(FidChg::Problem(wrong));
    wrong = drv; wrong.armMode = 0; CHECK(FidChg::Problem(wrong));
    wrong = drv; wrong.cpuidSignature = 0x7A0; CHECK(FidChg::Problem(wrong));
    wrong = drv; wrong.northbridgeId = 0x12341022; CHECK(FidChg::Problem(wrong));
    CHECK(!strcmp(FidChg::ErrorText(0), "done") && strstr(FidChg::ErrorText(FidChg::ERROR_BELOW_MIN), "below 5x") &&
          strstr(FidChg::ErrorText(FidChg::ERROR_ABOVE_MAX), "above the CPU maximum"));
    CHECK(!strcmp(FidChg::ErrorText(10), "no room to map the arm page") && strstr(FidChg::ErrorText(11), "locked") &&
          !strcmp(FidChg::ErrorText(12), "unrecognised driver answer"));
    CHECK(FidChg::Sgtc(200, 200) == 40000 && FidChg::Sgtc(1, 100) == 0x1000 && FidChg::Sgtc(2000, 600) == 0xFFFFF);
    CHECK(FidChg::ERROR_BELOW_MIN == 6 && FidChg::ERROR_ABOVE_MAX == 7);
    for (int i = 0; i < 32; ++i) CHECK((fid_codes[i] < FidChg::MIN_RATIO) == (i == 0x10 || i == 0x12));
    FidChgDriver driver;
    CHECK(!driver.Open("C:\\no-such-folder\\fidchg.sys") && !driver.IsOpen() && driver.Error() == "fidchg.sys not found");
    puts("PASS fidchg.sys layout, codes, checks and missing file");
    Nforce2Pll clock;
    CHECK(clock.init());
    bool active = true;
    const double xp = ClockEstimate::DesktopRatio(10, 0x00011008);
    CHECK(xp == 11);
    CHECK(ClockEstimate::Slider(2205 / xp, 220, true, clock.TableFsb(220)) == 2205 / 11.0);
    CHECK(ClockEstimate::Slider(2200 / xp, 220, false, 0) == 200);
    CHECK(ClockEstimate::DesktopRatio(8, 0x0e011008) == 10);
    CHECK(ClockEstimate::DesktopRatio(8, 0x04091008) == 13);
    CHECK(!ClockEstimate::DesktopRatio(10, 0xffffffff));
    CHECK(!ClockEstimate::DesktopRatio(10, 0));
    CHECK(!ClockEstimate::DesktopRatio(4, 0x00011008));
    puts("PASS desktop HWCR including 200x11 with stale 220 MHz readback");
    const double multi = ClockEstimate::Multiplier(2205, 220, 0, true);
    CHECK(multi == 11);
    CHECK(ClockEstimate::Slider(2205 / multi, 220, true, clock.TableFsb(220)) == 2205 / 11.0);
    CHECK(ClockEstimate::Slider(200.45, 200, true, clock.TableFsb(200)) == clock.TableFsb(200));
    CHECK(ClockEstimate::Multiplier(2420, 220, 0, true) == 11);
    CHECK(ClockEstimate::Multiplier(2200, 220, 14, true) == 10);
    CHECK(ClockEstimate::Multiplier(2700, 200, 3, true) == 13.5);
    CHECK(ClockEstimate::Multiplier(2100, 200, 0, false) == 10.5);
    CHECK(ClockEstimate::Multiplier(2200, 200, 255, true) == 11);
    CHECK(ClockEstimate::Multiplier(2200, 0, 0, true) == 11);
    puts("PASS fixed, high, mobile and missing FID clock estimates");
    CHECK(!clock.nforce2_fsb_read(0, &active) && !active);
    enabled = 1;
    pll = NFORCE2_PLL(240, 30);
    double raw = clock.nforce2_fsb_read(0, &active);
    CHECK(active && raw == 200);
    CHECK(clock.GetPllFromFsb(clock.TableFsb(raw)) != 0);
    mode = 1;
    pll = 0xffffffff;
    CHECK(clock.nforce2_fsb_read(0, &active) == 166.666666 && !active);
    CHECK(clock.nforce2_fsb_read(1) == 166);
    CHECK(!writes);
    const double base = clock.TableFsb(200);
    const double goal = clock.GetNextPll(220).first;
    const int first = clock.GetPllFromFsb(base), last = clock.GetPllFromFsb(goal);
    CHECK(first && last);
    pll = NFORCE2_PLL(220, 25);
    bool confirmed = true;
    CHECK(clock.nforce2_fsb_read(0, &active, &confirmed) == 220 && active && !confirmed);
    CHECK(clock.nforce2_set_fsb_pll(goal, 0, base) != 0 && !writes);
    CHECK(clock.nforce2_set_fsb_pll(goal, last, 2205 / xp) == 0);
    CHECK(history[0] == DWORD(first) && blocks > 2);
    printf("PLL %.3f -> %.3f in %d steps after sync\n", base, goal, blocks - 1);
    CHECK(clock.init());
    writes = blocks = 0;
    pll = last;
    CHECK(clock.nforce2_set_fsb_pll(goal, last, 0) != 0 && !writes);
    CHECK(clock.nforce2_set_fsb_pll(goal, last, 2205 / xp) == 0);
    CHECK(blocks > 2 && history[0] == DWORD(first) && pll == DWORD(last) && writes == blocks * 64);
    double pos = base;
    for (int i = 1; i < blocks; ++i) {
        std::pair<double,int> step = clock.GetNextPll(pos);
        CHECK(history[i] == DWORD(step.second));
        pos = step.first;
    }
    CHECK(pos == goal);
    int prior = blocks;
    // The timer still reports the boot clock after a successful change.
    for (int i = 0; i < 3; ++i) {
        raw = clock.nforce2_fsb_read(0, &active, &confirmed);
        const double current = clock.TableFsb(raw);
        CHECK(active && confirmed);
        CHECK(clock.GetPllFromFsb(current) == last);
        CHECK(ClockEstimate::Slider(current, raw, active, current) == goal);
        CHECK(blocks == prior);
    }
    pll = first;
    clock.nforce2_fsb_read(0, &active, &confirmed);
    CHECK(active && !confirmed);
    pll = last;
    CHECK(clock.nforce2_set_fsb_pll(base, first, base) == 0);
    CHECK(history[prior] == DWORD(clock.GetPrevPll(goal).second) && pll == DWORD(first));
    enabled = 4;
    clock.nforce2_fsb_read(0, &active, &confirmed);
    CHECK(!active && !confirmed);
    puts("PASS confirmed PLL readback and repeat Apply with stale CPU estimate");
    failures = 1;
    CHECK(clock.nforce2_set_fsb_pll(goal, last, base) != 0 && enabled == 4);
    failures = 0;
    prior = blocks;
    CHECK(clock.nforce2_set_fsb_pll(goal, last, base) == 0 && enabled == 5);
    CHECK(history[prior] == DWORD(first));
    puts("PASS first PLL sync, gradual ramp, reverse, enable flags and failed writes");
    Atxp1 chip;
    CHECK(!chip.Detect() && chip.Status() == Atxp1::NoController);
    mode = 2;
    CHECK(!chip.Detect() && chip.Status() == Atxp1::NoBase);
    mode = 3;
    CHECK(!chip.Detect() && chip.Status() == Atxp1::NoResponse);
    mode = 4;
    CHECK(!chip.Detect() && chip.Status() == Atxp1::SignatureMismatch);
    mode = 5;
    CHECK(chip.Detect() && chip.Status() == Atxp1::Detected);
    puts("PASS PLL and ATXP1");
    CHECK(wxEntryStart(argc, argv));
    CHECK(wxTheApp->CallOnInit());
    {
        wxFrame frame(NULL, wxID_ANY, "Hidden test");
        TAdvancedEdit edit(&frame);
        edit.SetValue("AB");
        wxColour clean = edit.GetBackgroundColour();
        edit.SetValue("ab", false);
        CHECK(!edit.isChanged && edit.GetBackgroundColour() == clean);
        edit.SetValue("CD", false);
        CHECK(edit.isChanged && edit.GetBackgroundColour() != clean);
        edit.SetValue("CD");
        CHECK(!edit.isChanged && !edit.IsModified() && edit.GetBackgroundColour() == clean);
        edit.wxTextCtrl::SetValue("1F");
        CHECK(edit.isChanged && edit.GetBackgroundColour() != clean);
        edit.SetValue("CD");
        CHECK(!edit.isChanged && edit.GetBackgroundColour() == clean);
    }
    wxTheApp->OnExit();
    wxEntryCleanup();
    puts("PASS profile and manual edit readback");
    return 0;
}
