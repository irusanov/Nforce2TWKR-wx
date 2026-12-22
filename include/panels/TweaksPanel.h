#ifndef TWEAKSPANEL_H
#define TWEAKSPANEL_H

// "Control" tab: CPU voltage (ATXP1), multiplier and K7 MSR tweaks

#include <vector>
#include "wx/wx.h"
#include "wx/spinctrl.h"
#include "Cpu.h"
#include "components/TReadonlyTextBox.h"
#include "../../utils/Atxp1.h"
#include "../../utils/FidChgDriver.h"
#include "FidMethod.h"

#define TWEAKS_PANEL_ROW_SPACING 2

// A single MSR bit exposed as a checkbox (same idea as MsrDef in RTWKR)
struct msr_bit_def_t {
    unsigned int msr;
    int bit;                // 0-63, bits 32-63 are in EDX
    const char* label;
    const char* tooltip;
    bool inverted;          // checkbox is checked when the bit is 0
    // Returns true if the bit can be changed on this CPU with the current register value
    bool (*isSupported)(const cpu_info_t& cpuInfo, unsigned long eax, unsigned long edx);
};

class TweaksPanel : public wxPanel {
public:
    TweaksPanel(wxWindow* parent, Cpu* cpu);

    // Re-read hardware values and update the controls
    void RefreshData();

    // Write changed values. Returns false if a write failed.
    bool Apply();

    // FidMethod from the settings. The method is looked for when the tab is shown.
    void SetFidMethod(int method);

private:
    struct tweak_control_t {
        const msr_bit_def_t* def;
        wxCheckBox* checkBox;
        bool savedState;
        bool supported;
    };

    Cpu* cpuReference;
    bool isK7;
    bool voltageChecked;
    void DetectVoltageController();
    std::vector<tweak_control_t> tweaks;

    // CPU voltage through the ATXP1 voltage controller (same method as 8rdavcore)
    Atxp1 atxp1;
    int savedVcoreSelection;
    wxStaticText* textVoltageStatus;
    wxChoice* choiceVcore;
    TReadonlyTextBox* textCpuVid;
    TReadonlyTextBox* textFidVidStatus;

    // On-the-fly multiplier (FID) change through FID_VID_CTL (mobile K7 with FID control)
    bool fidControlFlag;             // FidControl::Supported, without it only a confirmed attempt
    std::vector<int> targetFids;     // FID code for each choiceTargetFid item
    TReadonlyTextBox* textFidCurrent;
    TReadonlyTextBox* textFidStart;
    TReadonlyTextBox* textFidMax;
    wxChoice* choiceTargetFid;
    wxSpinCtrl* spinSgtc;
    wxCheckBox* checkClkCtl;
    wxCheckBox* checkIdleTimeout;
    wxButton* buttonApplyFid;
    wxStaticText* fidNote;
    wxString normalFidNote;

    // Method selected in the settings and the one in use, FID_METHOD_AUTO if none is usable
    int fidMethod;
    int fidActive;
    bool fidMethodReady;
    wxString fidUnavailable;         // why no method is usable
    wxString fidStatus;              // result of the last request
    wxStaticBoxSizer* fidGroup;

    // fidchg.sys, loaded only while it is the method in use
    FidChgDriver fidDriver;

    // BIOS SMI handler
    bool fidSmiChecked;
    bool fidSmiPresent;
    WORD fidSmiPort;                 // SMI command port, 0 if not found
    int fidSmiMax;
    int fidSmiStart;                 // answer of the startup FID query
    wxString fidSmiSource;

    void AddControls();
    void AddVoltageControls(wxSizer* mainSizer);
    void RefreshVoltage();
    bool ApplyVoltage();
    void AddFidControls(wxSizer* mainSizer);
    void RefreshFid();
    bool ApplyIdleTimeout();
    void SelectFidMethod();
    void EnableFidOptions(bool target, bool sgtc, bool direct);
    void ShowFidResult(const wxString& problem);
    void StopAfterLag();
    bool OpenFidDriver(wxString& problem);
    void RefreshFidDriver();
    void ApplyFidDriver(int targetFid);
    int LockedFid();
    void RefreshFidLocked();
    bool ApplyFidLocked(int targetFid);
    void DetectFidSmi();
    void RefreshFidSmi();
    void ApplyFidSmi(int targetFid);
    void FillTargetFids(int currentFid, int maxFid, int minRatio = 0);
    void OnApplyFidClick(wxCommandEvent& event);
    void UpdateHighlight(tweak_control_t& tweak);
    void SetChangedFont(wxWindow* window, bool changed);
    void OnCheckBoxClick(wxCommandEvent& event);
    void OnVcoreChange(wxCommandEvent& event);

    static bool ReadMsr(unsigned int msr, unsigned long& eax, unsigned long& edx);
    static bool GetBit(unsigned long eax, unsigned long edx, int bit);
    static bool AppendFidLog(const wxString& line);
};

#endif // TWEAKSPANEL_H
