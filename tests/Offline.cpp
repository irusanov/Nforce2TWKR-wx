// Standalone offline regression test. Link only the three units under test
// and wxWidgets. All OLS callbacks below are local mocks.
#include "components/TAdvancedEdit.h"
#include "../utils/Nforce2Pll.h"
#include "../utils/Atxp1.h"
#include <cstdio>
#include "ClockEstimate.h"
#include "PciClock.h"

#define CHECK(x) do { if (!(x)) { printf("Failed at line %d\n", __LINE__); return 1; } } while (0)
static int mode;
static BYTE enabled;
static DWORD pll, pciReg;
static int clockWrites;
static bool readFailure;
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
