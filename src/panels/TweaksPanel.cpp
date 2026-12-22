#include "TweaksPanel.h"
#include "Constants.h"
#include "ols/OlsApiInitExt.h"
#include "FidControl.h"
#include "FidSmi.h"
#include "SmiPort.h"
#include "../../utils/Utils.h"
#include <algorithm>
#include "wx/filename.h"
#include "wx/stdpaths.h"
#include "wx/datetime.h"

#ifndef MSR_K7_SYSCFG
#define MSR_K7_SYSCFG 0xc0010010
#endif

// CLK_CTL value written before the FID change when the option is checked
#define FID_CLK_CTL_VALUE      0x20079263

// FID_VID_CTL (0xC0010041) fields, layout as in Linux powernow-k7
#define FID_CTL_FID_MASK       0x0000001F    // EAX[4:0]   target FID
#define FID_CTL_VID_MASK       0x00001F00    // EAX[12:8]  target VID
#define FID_CTL_FIDC           0x00010000    // EAX[16]    FID change
#define FID_CTL_VIDC           0x00020000    // EAX[17]    VID change
#define FID_CTL_FIDCHGRATIO    0x00100000    // EAX[20]
#define FID_CTL_SGTC_MASK      0x000FFFFF    // EDX[19:0]  stop grant timeout count (FSB clocks)

// POST codes written to port 80h around the FID change, to see where a hang happens
#define FID_POST_PORT          0x80
#define FID_POST_BEFORE        0xF1
#define FID_POST_WRITTEN       0xF2
#define FID_POST_DONE          0xF3

#define FID_SGTC_DEFAULT_US    200
#define FID_SGTC_MAX_US        2000

#define FID_LOG_FILE_NAME      "fidchange.log"

// ---------------------------------------------------------------------------
// Supported checks
// ---------------------------------------------------------------------------

// SSE exists on Palomino (model 6) and newer K7 cores, model 6 - 10
static bool IsSseDisableSupported(const cpu_info_t& cpuInfo, unsigned long eax, unsigned long edx) {
    return cpuInfo.model >= 6 && cpuInfo.model <= 10;
}

// AMD tech note 27212: Thoroughbred-B (model 8 stepping 1) and newer.
// Only toggle bit 30 when CLK_CTL[31:20] is the known 0x200 or 0x600 value.
static bool IsClkCtlSupported(const cpu_info_t& cpuInfo, unsigned long eax, unsigned long edx) {
    bool model = (cpuInfo.model == 8 && cpuInfo.stepping >= 1) || cpuInfo.model > 8;
    return model && (eax & 0xBFF00000) == 0x20000000;
}

// ---------------------------------------------------------------------------
// Tweakable bits
//
// Only bits with a verified meaning on K7 are listed here. Add new entries
// to this table, the UI is generated from it.
// ---------------------------------------------------------------------------

static const msr_bit_def_t tweakDefs[] = {
    {
        MSR_K7_HWCR, 15,
        "Enable SSE (HWCR SSEDIS = 0)",
        "HWCR[15] SSEDIS. Some BIOSes leave SSE disabled on Palomino, Morgan, Thoroughbred and Barton.\n"
        "Programs detect SSE when they start, restart them after changing this.\n"
        "Don't disable SSE while programs that use it are running.",
        true,
        IsSseDisableSupported
    },
    {
        MSR_K7_CLK_CTL, 30,
        "CLK_CTL 0x200xxxxx (AMD TN 27212)",
        "CLK_CTL[31:20] = 0x200 instead of 0x600.\n"
        "AMD tech note 27212: Thoroughbred-B and newer are more robust with this value,\n"
        "Linux sets it automatically. Mostly relevant with CPU/halt disconnect enabled.",
        true,
        IsClkCtlSupported
    },
};

// ---------------------------------------------------------------------------

TweaksPanel::TweaksPanel(wxWindow* parent, Cpu* cpu)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL, wxPanelNameStr),
      cpuReference(cpu),
      isK7(false),
      voltageChecked(false),
      savedVcoreSelection(wxNOT_FOUND),
      textVoltageStatus(NULL),
      choiceVcore(NULL),
      textCpuVid(NULL),
      textFidVidStatus(NULL),
      fidControlFlag(false),
      textFidCurrent(NULL),
      textFidStart(NULL),
      textFidMax(NULL),
      choiceTargetFid(NULL),
      spinSgtc(NULL),
      checkClkCtl(NULL),
      checkIdleTimeout(NULL),
      buttonApplyFid(NULL),
      fidNote(NULL),
      fidMethod(FID_METHOD_AUTO),
      fidActive(FID_METHOD_AUTO),
      fidMethodReady(false),
      fidGroup(NULL),
      fidSmiChecked(false),
      fidSmiPresent(false),
      fidSmiPort(0),
      fidSmiMax(-1),
      fidSmiStart(-1) {

    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    isK7 = cpuInfo.isAmd && cpuInfo.family == 6;
    fidControlFlag = FidControl::Supported();

    // OnPageChanged refreshes this panel when the CPU tab is first selected.
    AddControls();
    choiceVcore->Disable();
}

bool TweaksPanel::ReadMsr(unsigned int msr, unsigned long& eax, unsigned long& edx) {
    eax = 0;
    edx = 0;
    return Rdmsr(msr, &eax, &edx) != 0;
}

bool TweaksPanel::GetBit(unsigned long eax, unsigned long edx, int bit) {
    if (bit < 32) {
        return Utils::GetBits(eax, bit, 1) == 1;
    }

    return Utils::GetBits(edx, bit - 32, 1) == 1;
}

void TweaksPanel::AddVoltageControls(wxSizer* mainSizer) {
    wxStaticBoxSizer* groupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("CPU Voltage"));

    textVoltageStatus = new wxStaticText(this, wxID_ANY, _("Voltage controller not checked."));
    groupSizer->Add(textVoltageStatus, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    // VCore selection: first item restores the CPU VID, then 1.850 V - 1.100 V
    wxArrayString vcoreChoices;
    vcoreChoices.Add(_("CPU VID (default)"));
    for (int vid = 0; vid <= ATXP1_MAX_VID; vid++) {
        vcoreChoices.Add(wxString::Format("%.3f V", Atxp1::VidToMillivolts(vid) / 1000.0));
    }

    wxFlexGridSizer* grid = new wxFlexGridSizer(2, 4, TWEAKS_PANEL_ROW_SPACING, 5);
    grid->AddGrowableCol(1, 1);

    choiceVcore = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxSize(120, -1), vcoreChoices);
    choiceVcore->SetToolTip(_("Vcore through the ATXP1 voltage controller, changed in 25 mV steps.\n"
                              "The override may stay active after a reboot or standby on some boards,\n"
                              "set CPU VID (default) before shutting down if you undervolt."));
    choiceVcore->Bind(wxEVT_CHOICE, &TweaksPanel::OnVcoreChange, this);
    textCpuVid = new TReadonlyTextBox(this, wxEmptyString, 80);
    textFidVidStatus = new TReadonlyTextBox(this, wxEmptyString, 120);
    textFidVidStatus->SetToolTip(_("Current multiplier and VID from MSR FID_VID_STATUS (read only).\n"
                                   "See Multiplier (FID) change below for on-the-fly multiplier changes."));

    grid->Add(new wxStaticText(this, wxID_ANY, _("VCore")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(choiceVcore, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(new wxStaticText(this, wxID_ANY, _("CPU VID")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(textCpuVid, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);

    grid->Add(new wxStaticText(this, wxID_ANY, _("FID/VID")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(textFidVidStatus, 0, wxALIGN_CENTER_VERTICAL);
    grid->AddSpacer(0);
    grid->AddSpacer(0);

    groupSizer->Add(grid, 0, wxEXPAND | wxBOTTOM, 5);
    mainSizer->Add(groupSizer, 0, wxEXPAND | wxALL, 5);
}

void TweaksPanel::DetectVoltageController() {
    // SMBus probing is unrelated to reading chipset timings or clocks.
    voltageChecked = true;
    if (isK7) atxp1.Detect();
    if (atxp1.IsPresent()) {
        textVoltageStatus->SetLabel(wxString::Format(_("ATXP1 voltage controller (SMBus %04X, address %02X)"),
                                                     atxp1.GetSmbusBase(), atxp1.GetAddress()));
    } else {
        wxString why;
        if (!isK7) why = _("ATXP1 detection requires a K7 CPU.");
        else switch (atxp1.Status()) {
            case Atxp1::NoController: why = _("ATXP1 unavailable. No supported nForce2 SMBus controller."); break;
            case Atxp1::NoBase: why = _("ATXP1 unavailable. No readable SMBus I/O base."); break;
            case Atxp1::NoResponse: why = _("ATXP1 unavailable. No SMBus reply at 37h or 4Eh."); break;
            default: why = _("SMBus replied, but the ATXP1 identification check failed."); break;
        }
        textVoltageStatus->SetLabel(why);
    }
    Layout();
}

void TweaksPanel::RefreshVoltage() {
    if (!voltageChecked) DetectVoltageController();
    // FID/VID status from the CPU (read only)
    unsigned long eax, edx;

    if (fidControlFlag && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx)) {
        int cfid = eax & 0x1f;
        int cvid = edx & 0x1f;
        textFidVidStatus->SetValue(wxString::Format("x%.1f / %.3f V", fid_codes[cfid] / 10.0, Atxp1::VidToMillivolts(cvid) / 1000.0));
    } else {
        textFidVidStatus->SetValue("N/A");
    }

    if (!atxp1.IsPresent()) {
        choiceVcore->Enable(false);
        textCpuVid->SetValue("N/A");
        savedVcoreSelection = wxNOT_FOUND;
        return;
    }

    int cpuVid = atxp1.ReadCpuVid();
    bool overrideEnabled = false;
    int currentVid = atxp1.ReadCurrentVid(&overrideEnabled);

    textCpuVid->SetValue(cpuVid != ATXP1_NO_VID ? wxString::Format("%.3f V", Atxp1::VidToMillivolts(cpuVid) / 1000.0) : wxString("N/A"));

    if (currentVid == ATXP1_NO_VID) {
        savedVcoreSelection = wxNOT_FOUND;
    } else if (!overrideEnabled) {
        savedVcoreSelection = 0;
    } else {
        savedVcoreSelection = currentVid <= ATXP1_MAX_VID ? currentVid + 1 : wxNOT_FOUND;
    }

    choiceVcore->SetSelection(savedVcoreSelection);
    choiceVcore->Enable(currentVid != ATXP1_NO_VID);
    SetChangedFont(choiceVcore, false);
}

bool TweaksPanel::ApplyVoltage() {
    if (!atxp1.IsPresent() || !choiceVcore->IsEnabled()) {
        return true;
    }

    int selection = choiceVcore->GetSelection();

    if (selection == wxNOT_FOUND || selection == savedVcoreSelection) {
        return true;
    }

    if (selection == 0) {
        return atxp1.RestoreCpuVid();
    }

    int vid = selection - 1;
    int cpuVid = atxp1.ReadCpuVid();

    // Ask before going above the CPU default voltage (lower VID = higher voltage)
    if (cpuVid != ATXP1_NO_VID && vid < cpuVid) {
        wxString msg = wxString::Format(_("Set Vcore to %.3f V, above the CPU default of %.3f V?"),
                                        Atxp1::VidToMillivolts(vid) / 1000.0, Atxp1::VidToMillivolts(cpuVid) / 1000.0);

        if (wxMessageBox(msg, _("Confirmation"), wxYES_NO | wxICON_WARNING, this) != wxYES) {
            return true;
        }
    }

    return atxp1.SetVid(vid);
}

void TweaksPanel::OnVcoreChange(wxCommandEvent& event) {
    bool changed = choiceVcore->GetSelection() != savedVcoreSelection;
    SetChangedFont(choiceVcore, changed);
}

// ---------------------------------------------------------------------------
// Multiplier (FID) change
// ---------------------------------------------------------------------------

// Appends one line to fidchange.log next to the exe. The file is flushed to
// disk and closed before returning, so the line survives a hard lock.
bool TweaksPanel::AppendFidLog(const wxString& line) {
    wxString path = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPathWithSep() + FID_LOG_FILE_NAME;
    HANDLE file = CreateFileA(path.mb_str(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    wxString text = line + "\r\n";
    wxCharBuffer buffer = text.mb_str();
    DWORD written = 0;
    BOOL ok = WriteFile(file, buffer.data(), (DWORD)strlen(buffer.data()), &written, NULL);
    BOOL flushed = FlushFileBuffers(file);
    CloseHandle(file);

    return ok && flushed && written == strlen(buffer.data());
}

static bool CompareFidByRatio(int a, int b) {
    return fid_codes[a] < fid_codes[b];
}

void TweaksPanel::AddFidControls(wxSizer* mainSizer) {
    wxStaticBoxSizer* groupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("Multiplier (FID)"));
    fidGroup = groupSizer;

    wxFlexGridSizer* statusGrid = new wxFlexGridSizer(1, 6, TWEAKS_PANEL_ROW_SPACING, 5);
    textFidCurrent = new TReadonlyTextBox(this, wxEmptyString, 50);
    textFidStart = new TReadonlyTextBox(this, wxEmptyString, 50);
    textFidMax = new TReadonlyTextBox(this, wxEmptyString, 50);
    textFidCurrent->SetToolTip(_("FID_VID_STATUS CFID [4:0]"));
    textFidStart->SetToolTip(_("FID_VID_STATUS SFID [12:8]"));
    textFidMax->SetToolTip(_("FID_VID_STATUS MFID [20:16]"));

    statusGrid->Add(new wxStaticText(this, wxID_ANY, _("Current")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    statusGrid->Add(textFidCurrent, 0, wxALIGN_CENTER_VERTICAL);
    statusGrid->Add(new wxStaticText(this, wxID_ANY, _("Start")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    statusGrid->Add(textFidStart, 0, wxALIGN_CENTER_VERTICAL);
    statusGrid->Add(new wxStaticText(this, wxID_ANY, _("Max")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    statusGrid->Add(textFidMax, 0, wxALIGN_CENTER_VERTICAL);
    groupSizer->Add(statusGrid, 0, wxEXPAND | wxTOP | wxBOTTOM, TWEAKS_PANEL_ROW_SPACING + 1);

    wxFlexGridSizer* grid = new wxFlexGridSizer(1, 5, TWEAKS_PANEL_ROW_SPACING, 5);
    choiceTargetFid = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxSize(100, -1));
    choiceTargetFid->SetToolTip(_("Target multiplier. Values above the maximum (MFID) of the CPU are marked \"> max\"."));
    spinSgtc = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(60, -1),
                              wxSP_ARROW_KEYS, 1, FID_SGTC_MAX_US, FID_SGTC_DEFAULT_US);
    spinSgtc->SetToolTip(_("Stop grant timeout in microseconds, the time the CPU waits for the PLL to lock.\n"
                           "Written to FID_VID_CTL as FSB clocks (us * FSB MHz)."));
    buttonApplyFid = new wxButton(this, wxID_ANY, _("Apply"));
    buttonApplyFid->Bind(wxEVT_BUTTON, &TweaksPanel::OnApplyFidClick, this);

    grid->Add(new wxStaticText(this, wxID_ANY, _("Target")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(choiceTargetFid, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(new wxStaticText(this, wxID_ANY, _("SGTC (us)")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(spinSgtc, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(buttonApplyFid, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    groupSizer->Add(grid, 0, wxEXPAND | wxTOP | wxBOTTOM, TWEAKS_PANEL_ROW_SPACING + 1);

    checkClkCtl = new wxCheckBox(this, wxID_ANY, wxString::Format(_("Set CLK_CTL %08X first"), FID_CLK_CTL_VALUE));
    checkClkCtl->SetToolTip(_("Writes CLK_CTL EAX before the FID change, EDX is kept as read."));
    checkClkCtl->SetValue(false);
    groupSizer->Add(checkClkCtl, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    checkIdleTimeout = new wxCheckBox(this, wxID_ANY, _("Apply NVIDIA 80 ns idle timeout workaround"));
    checkIdleTimeout->SetValue(false);
    checkIdleTimeout->SetToolTip(_("Sets D0F0 6Ch bits 23:16 to 01h before a confirmed multiplier change. "
                                   "Unchecking leaves the current register unchanged. Reboot for a baseline test."));
    groupSizer->Add(checkIdleTimeout, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    wxString noteText;
    if (!isK7) {
        noteText = _("Not a K7 CPU, multiplier change is disabled.");
    } else {
        noteText = _("FID control: yes (CPUID 80000007h EDX[1])");
        noteText += _("\nExperimental. Every attempt is logged to " FID_LOG_FILE_NAME " next to the exe.");
    }
    normalFidNote = noteText;
    fidNote = new wxStaticText(this, wxID_ANY, noteText);
    groupSizer->Add(fidNote, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    if (!fidControlFlag) {
        choiceTargetFid->Enable(false);
        spinSgtc->Enable(false);
        checkClkCtl->Enable(false);
        checkIdleTimeout->Enable(false);
        buttonApplyFid->Enable(false);
    }

    mainSizer->Add(groupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);
}

static wxString FidText(int fid) {
    return FidSmi::IsFid(fid) ? wxString::Format("x%.1f", fid_codes[fid] / 10.0) : wxString("N/A");
}

static wxString SmiAnswerText(int answer) {
    return answer < 0 ? wxString("port access failed") : wxString::Format("%02Xh", answer);
}

// All multipliers sorted by ratio. Ratios above maxFid are marked, -1 marks none.
// Ratios below minRatio (fid_codes units) are marked too.
void TweaksPanel::FillTargetFids(int currentFid, int maxFid, int minRatio) {
    targetFids.clear();
    choiceTargetFid->Clear();

    for (int fid = 0; fid < (int)COUNT_OF(fid_codes); fid++) {
        targetFids.push_back(fid);
    }
    std::sort(targetFids.begin(), targetFids.end(), CompareFidByRatio);

    for (size_t i = 0; i < targetFids.size(); i++) {
        bool aboveMax = maxFid >= 0 && fid_codes[targetFids[i]] > fid_codes[maxFid];
        bool belowMin = fid_codes[targetFids[i]] < minRatio;
        choiceTargetFid->Append(FidText(targetFids[i]) + (aboveMax ? " (> max)" : belowMin ? " (< min)" : ""));
        if (targetFids[i] == currentFid) {
            choiceTargetFid->SetSelection(i);
        }
    }
}

// Looks for the BIOS SMI handler once, K7 on nForce2 only (Cpu needs an nForce2)
void TweaksPanel::DetectFidSmi() {
    if (fidSmiChecked || !isK7) {
        return;
    }
    fidSmiChecked = true;

    SmiPort::Source source;
    fidSmiPort = SmiPort::Find(source);

    // MCP LPC bridge PM base. Only documented for the first nForce, so it is logged but not used.
    DWORD lpc = FindPciDeviceById(0x10DE, 0x0060, 0), pmBase = 0;
    bool pmBaseOk = lpc != 0xFFFFFFFF && ReadPciConfigDwordEx(lpc, 0x10, &pmBase);

    // Logged before the first write to the port
    wxString line = wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") + " BIOS SMI ";
    AppendFidLog(line + (fidSmiPort ? wxString::Format("port: %04Xh (%s)", fidSmiPort,
                                                       source == SmiPort::Acpi ? "ACPI FADT" : "blind probe")
                                    : wxString("port: not found")) +
                 ", LPC 10h=" + (pmBaseOk ? wxString::Format("%08lX", pmBase) : wxString("N/A")));
    if (!fidSmiPort) {
        return;
    }

    fidSmiPresent = FidSmi::Detect(fidSmiPort, fidSmiMax);
    line += "detect: ";
    if (!fidSmiPresent) {
        AppendFidLog(line + "absent, answer=" + SmiAnswerText(fidSmiMax));
        return;
    }

    fidSmiStart = FidSmi::Call(fidSmiPort, FidSmi::QUERY_START);
    int current = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);
    AppendFidLog(line + wxString::Format("present, max=%s (%s) start=%s (%s) current=%s (%s)",
                                         SmiAnswerText(fidSmiMax), FidText(fidSmiMax),
                                         SmiAnswerText(fidSmiStart), FidText(fidSmiStart),
                                         SmiAnswerText(current), FidText(current)));
    fidSmiSource = SmiPort::SourceName(source);
}

void TweaksPanel::RefreshFidSmi() {
    int current = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);

    textFidCurrent->SetValue(FidText(current));
    textFidStart->SetValue(FidText(fidSmiStart));
    textFidMax->SetValue(FidText(fidSmiMax));
    FillTargetFids(current, -1);
    EnableFidOptions(true, false, false);

    fidGroup->GetStaticBox()->SetLabel(wxString::Format(_("Multiplier (FID) via BIOS SMI (%04Xh, %s)"), fidSmiPort, fidSmiSource));
    textFidCurrent->SetToolTip(_("Current FID reported by the BIOS SMI handler"));
    textFidStart->SetToolTip(_("Startup FID reported by the BIOS SMI handler"));
    textFidMax->SetToolTip(_("Maximum FID reported by the BIOS SMI handler"));
    choiceTargetFid->SetToolTip(_("Target multiplier. The CPU limits requests above its maximum."));

    fidNote->SetLabel(_("The BIOS SMI handler changes the multiplier.\n") +
                      (fidStatus.empty() ? wxString(_("Every request is logged to " FID_LOG_FILE_NAME " next to the exe."))
                                         : fidStatus));
}

void TweaksPanel::ApplyFidSmi(int targetFid) {
    int before = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);
    bool same = before == targetFid;

    wxString msg = same
        ? wxString::Format(_("Target %s is the current multiplier.\nThis still runs a full FID change cycle at the same ratio.\n\n"),
                           FidText(targetFid))
        : wxString::Format(_("Change the multiplier from %s to %s via BIOS SMI?\n\n"), FidText(before), FidText(targetFid));
    msg += _("This is experimental. Save your work first, the system may hard-lock.\n\nContinue?");
    if (wxMessageBox(msg, _("Confirmation"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) {
        return;
    }

    // Log first: closed and flushed before the SMI is triggered
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                 wxString::Format(" BIOS SMI request: current=%s (%s) target FID=%02Xh (%s)%s",
                                  SmiAnswerText(before), FidText(before), targetFid, FidText(targetFid),
                                  same ? " forced" : ""));

    int answer = FidSmi::Switch(fidSmiPort, targetFid, same);
    // Without an SMI the data port would still hold the request, so ask again
    int now = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);

    wxString problem;
    if (answer == FidSmi::LAG_FAILED) {
        problem = _("chipset lag check failed");
    } else if (answer == FidSmi::BAD_REQUEST) {
        problem = _("request rejected");
    } else if (!FidSmi::IsFid(answer)) {
        problem = _("unexpected answer ") + SmiAnswerText(answer);
    } else if (now != answer) {
        problem = _("answer and current FID differ");
    }

    fidStatus = wxString::Format(_("Requested %s -> now %s"), FidText(targetFid), FidText(now));
    if (FidSmi::IsFid(now)) {
        fidStatus += wxString::Format(", FID %02Xh", now);
    }
    AppendFidLog(wxString::Format("    answer=%s, current=%s", SmiAnswerText(answer), SmiAnswerText(now)));
    ShowFidResult(problem);
}

// Adds the problem, if any, to the result of a request, logs it and updates the tab
void TweaksPanel::ShowFidResult(const wxString& problem) {
    if (!problem.empty()) {
        fidStatus += " (" + problem + ")";
    }
    AppendFidLog("    " + fidStatus);

    RefreshData();

    if (!problem.empty()) {
        wxMessageBox(fidStatus + _("\nDetails in " FID_LOG_FILE_NAME "."), _("Multiplier"),
                     wxOK | wxICON_WARNING, this);
    }
}

// target: list and Apply. direct: options of the direct FID_VID_CTL write.
void TweaksPanel::EnableFidOptions(bool target, bool sgtc, bool direct) {
    choiceTargetFid->Enable(target);
    buttonApplyFid->Enable(target);
    spinSgtc->Enable(sgtc);
    checkClkCtl->Enable(direct);
    checkIdleTimeout->Enable(direct);
    if (!direct) {
        checkClkCtl->SetValue(false);
        checkIdleTimeout->SetValue(false);
    }
}

// Loads fidchg.sys and checks that it supports this system
bool TweaksPanel::OpenFidDriver(wxString& problem) {
    wxString path = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPathWithSep() + "fidchg.sys";
    FidChg::Status status;

    // Logged before the driver is loaded
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") + " fidchg.sys: loading");
    if (!fidDriver.Open((const char*)path.mb_str()) || !fidDriver.ReadStatus(status)) {
        problem = fidDriver.Error();
    } else {
        AppendFidLog(wxString::Format("    interface=%lu arm mode=%lu CR4=%08lX CPUID=%08lX power=%08lX "
                                      "FID_VID_STATUS=%08lX:%08lX C0010104=%08lX C0010103=%08lX "
                                      "NB=%08lX E0=%08lX E4=%08lX lag=%lu",
                                      status.interfaceVersion, status.armMode, status.cr4, status.cpuidSignature,
                                      status.cpuidPower, status.fidVidHigh, status.fidVidLow, status.upperAddress,
                                      status.specialCycleBase, status.northbridgeId, status.northbridgeE0,
                                      status.northbridgeE4, status.lag));
        const char* reason = FidChg::Problem(status);
        if (!reason) {
            return true;
        }
        problem = reason;
    }

    fidDriver.Close();
    AppendFidLog("    not usable: " + problem);
    return false;
}

void TweaksPanel::RefreshFidDriver() {
    FidChg::Status status;
    bool ok = fidDriver.ReadStatus(status);
    int current = ok ? FidChg::CurrentFid(status.fidVidLow) : -1;
    int start = ok ? FidChg::StartFid(status.fidVidLow) : -1;
    int max = ok ? FidChg::MaxFid(status.fidVidLow) : -1;

    textFidCurrent->SetValue(FidText(current));
    textFidStart->SetValue(FidText(start));
    textFidMax->SetValue(FidText(max));
    textFidCurrent->SetToolTip(_("FID_VID_STATUS CFID [4:0], read by fidchg.sys"));
    textFidStart->SetToolTip(_("FID_VID_STATUS SFID [12:8], read by fidchg.sys"));
    textFidMax->SetToolTip(_("FID_VID_STATUS MFID [20:16], read by fidchg.sys"));
    choiceTargetFid->SetToolTip(_("Target multiplier. fidchg.sys refuses the marked ones: below 5x (< min) and above the CPU maximum (> max).\n"
                                  "The BIOS SMI method accepts multipliers below 5x."));
    fidGroup->GetStaticBox()->SetLabel(_("Multiplier (FID) via fidchg.sys"));

    if (ok) {
        FillTargetFids(current, max, FidChg::MIN_RATIO);
    } else {
        targetFids.clear();
        choiceTargetFid->Clear();
    }

    // With a lag every further southbridge write goes wrong, only a reset helps
    bool usable = ok && status.lag == 0;
    EnableFidOptions(usable, usable, false);

    wxString note = !ok ? wxString(fidDriver.Error())
                    : wxString::Format(status.lag ? _("I/O lag %lu: press the reset button.") : _("I/O lag: %lu"), status.lag);
    fidNote->SetLabel(note + "\n" + (fidStatus.empty()
        ? wxString(_("Every request is logged to " FID_LOG_FILE_NAME " next to the exe.")) : fidStatus));
}

void TweaksPanel::ApplyFidDriver(int targetFid) {
    FidChg::Status status;
    if (!fidDriver.ReadStatus(status) || status.lag != 0) {
        RefreshFid();
        return;
    }

    int before = FidChg::CurrentFid(status.fidVidLow);
    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    int fsbMhz = cpuInfo.fsb > 0 ? (int)(cpuInfo.fsb + 0.5) : 100;
    DWORD sgtc = FidChg::Sgtc(spinSgtc->GetValue(), fsbMhz);

    wxString msg = wxString::Format(_("Change the multiplier from %s to %s via fidchg.sys?\n\n"),
                                    FidText(before), FidText(targetFid));
    msg += _("This is experimental. Save your work first, the system may hard-lock.\n\nContinue?");
    if (wxMessageBox(msg, _("Confirmation"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) {
        return;
    }

    // Log first: closed and flushed before the change
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                 wxString::Format(" fidchg.sys request: current FID=%02Xh (%s) target FID=%02Xh (%s) SGTC=%lu (%d us * %d MHz)",
                                  before, FidText(before), targetFid, FidText(targetFid), sgtc, spinSgtc->GetValue(), fsbMhz));

    FidChg::SetReply reply;
    wxString problem;
    fidStatus = wxString::Format(_("Requested %s, FID %02Xh"), FidText(targetFid), targetFid);

    if (!fidDriver.SetFid(targetFid, sgtc, reply)) {
        problem = fidDriver.Error();
    } else if (reply.error == 0 && reply.lag != 0) {
        // Southbridge writes are shifted now, a log write could damage the disk
        EnableFidOptions(false, false, false);
        wxMessageBox(wxString::Format(_("I/O lag %lu after the change.\nPress the reset button now, do not shut down Windows."), reply.lag),
                     _("Multiplier"), wxOK | wxICON_ERROR, this);
        return;
    } else {
        AppendFidLog(wxString::Format("    status=%lu NB FID=%02lXh SGTC=%lu slot=%lXh FID_VID_STATUS=%08lX:%08lX "
                                      "E0=%08lX E4=%08lX lag=%lu TSC=%08lX:%08lX",
                                      reply.error, reply.northbridgeFid, reply.sgtc, reply.pageSlot, reply.fidVidHigh,
                                      reply.fidVidLow, reply.northbridgeE0, reply.northbridgeE4, reply.lag,
                                      reply.tscHigh, reply.tscLow));
        if (reply.error != 0) {
            problem = FidChg::ErrorText(reply.error);
            if (reply.error == FidChg::ERROR_BELOW_MIN) {
                problem += _(". The BIOS SMI method accepts them");
            }
        } else {
            int now = FidChg::CurrentFid(reply.fidVidLow);
            fidStatus += wxString::Format(_(" -> now %s, FID %02Xh"), FidText(now), now);
            if (now != targetFid) {
                problem = _("the CPU did not switch");
            }
        }
    }
    ShowFidResult(problem);
}

void TweaksPanel::SetFidMethod(int method) {
    if (method == fidMethod) {
        return;
    }
    fidMethod = method;
    fidMethodReady = false;
    fidStatus.clear();
    if (IsShownOnScreen()) {
        RefreshFid();
    }
}

// Finds the method to use for the setting. Auto never ends in the direct MSR write.
void TweaksPanel::SelectFidMethod() {
    if (fidMethodReady || !isK7) {
        return;
    }
    fidMethodReady = true;
    fidActive = FID_METHOD_AUTO;
    fidUnavailable.clear();
    fidDriver.Close();

    // A locked CPU faults on the FID MSRs. In the SMI handler that hangs the system.
    if (!fidControlFlag) {
        fidActive = fidMethod == FID_METHOD_DIRECT ? FID_METHOD_DIRECT : FID_METHOD_AUTO;
        AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                     wxString::Format(" CPUID=%08X without FID control: no SMI sent, no driver loaded, only confirmed attempts",
                                      cpuReference->GetCpuInfo().cpuid));
        return;
    }

    if (fidMethod == FID_METHOD_DIRECT) {
        fidActive = FID_METHOD_DIRECT;
        return;
    }
    if (fidMethod != FID_METHOD_DRIVER) {
        DetectFidSmi();
        if (fidSmiPresent) {
            fidActive = FID_METHOD_SMI;
            return;
        }
        fidUnavailable = _("BIOS SMI handler not found.");
    }
    if (fidMethod != FID_METHOD_SMI) {
        wxString problem;
        if (OpenFidDriver(problem)) {
            fidActive = FID_METHOD_DRIVER;
            return;
        }
        fidUnavailable += (fidUnavailable.empty() ? "" : "\n") + problem;
    }
}

// Multiplier of a CPU without FID control as a FID code, -1 if unknown
int TweaksPanel::LockedFid() {
    int ratio = (int)(cpuReference->GetCpuInfo().multi * 2 + 0.5) * 5;
    for (int fid = 0; fid < (int)COUNT_OF(fid_codes); fid++) {
        if (fid_codes[fid] == ratio) return fid;
    }
    return -1;
}

// Shows the tab without an SMI or a FID MSR access
void TweaksPanel::RefreshFidLocked() {
    bool direct = fidActive == FID_METHOD_DIRECT;

    cpuReference->RefreshClockEstimate();
    const cpu_info_t& cpu = cpuReference->GetCpuInfo();
    textFidCurrent->SetValue(cpu.multi <= 0 ? wxString("N/A") : wxString::Format(cpu.usedHwcr ? "x%.1f" : "~x%.1f", cpu.multi));
    textFidCurrent->SetToolTip(cpu.usedHwcr ? _("Startup multiplier from HWCR") : _("Estimated from the clocks"));
    textFidStart->SetValue("N/A");
    textFidMax->SetValue("N/A");

    FillTargetFids(LockedFid(), -1);
    EnableFidOptions(true, direct, direct);
    choiceTargetFid->SetToolTip(_("Target multiplier. The CPU will most likely refuse it."));
    fidGroup->GetStaticBox()->SetLabel(direct ? _("Multiplier (FID), locked CPU, direct MSR (unsafe)") : _("Multiplier (FID), locked CPU"));
    fidNote->SetLabel(_("CPU reports no multiplier control (locked).\n") +
                      (fidStatus.empty() ? wxString(_("A change may hang the board.")) : fidStatus));
}

// Attempt on a CPU without FID control. Returns true if the direct method can go on.
bool TweaksPanel::ApplyFidLocked(int targetFid) {
    wxString time = wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S");
    fidStatus = wxString::Format(_("Requested %s, FID %02Xh"), FidText(targetFid), targetFid);

    if (fidMethod == FID_METHOD_DRIVER) {
        AppendFidLog(time + " attempt on a locked CPU, fidchg.sys");
        ShowFidResult(wxString::Format(_("fidchg.sys refuses this CPU: %s. Not loaded"), FidChg::ErrorText(8)));
        return false;
    }

    if (wxMessageBox(wxString::Format(_("The CPU reports no multiplier control (locked).\n"
                                        "Trying to set %s may lock up the system. Save your work first.\n\nTry it anyway?"), FidText(targetFid)),
                     _("Confirmation"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) {
        fidStatus.clear();
        return false;
    }

    if (fidActive == FID_METHOD_DIRECT) {
        unsigned long eax, edx;
        AppendFidLog(time + wxString::Format(" attempt on a locked CPU, direct MSR: target FID=%02Xh (%s)", targetFid, FidText(targetFid)));
        if (!ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx)) {
            ShowFidResult(_("the CPU faulted on MSR C0010042, nothing written"));
            return false;
        }
        AppendFidLog(wxString::Format("    FID_VID_STATUS=%08lX:%08lX is readable, going on", edx, eax));
        return true;
    }

    // Only the port the BIOS names, no probing for an attempt
    WORD port = SmiPort::FromAcpi();
    bool same = targetFid == LockedFid();
    AppendFidLog(time + wxString::Format(" attempt on a locked CPU, BIOS SMI port %04Xh: target FID=%02Xh (%s)%s",
                                         port, targetFid, FidText(targetFid), same ? " forced" : ""));
    if (!port) {
        ShowFidResult(_("SMI port not found in the ACPI table, nothing sent"));
        return false;
    }

    // Safe with every handler version, the attempt itself is only sent to one that supports it
    FidSmi::AttemptSupport support = FidSmi::CheckAttempt(port);
    if (support != FidSmi::Supported) {
        ShowFidResult(support == FidSmi::HandlerTooOld ? _("BIOS handler too old for forced attempts, nothing changed") :
                      support == FidSmi::NoHandler ? _("the BIOS has no SMI handler for this, nothing changed") :
                      _("port access failed"));
        return false;
    }

    AppendFidLog("    handler supports attempts, sending");
    int answer = FidSmi::Attempt(port, targetFid, same);
    if (answer == FidSmi::LAG_FAILED) {
        // Southbridge writes are shifted now, a log write could damage the disk
        EnableFidOptions(false, false, false);
        wxMessageBox(_("I/O lag after the change.\nPress the reset button now, do not shut down Windows."),
                     _("Multiplier"), wxOK | wxICON_ERROR, this);
        return false;
    }

    AppendFidLog("    answer=" + SmiAnswerText(answer));
    wxString problem;
    if (FidSmi::IsFid(answer)) {
        fidStatus += wxString::Format(_(" -> now %s, FID %02Xh"), FidText(answer), answer);
        if (answer != targetFid) problem = _("the CPU did not take the requested one");
    } else if (answer == FidSmi::CPU_REFUSED) {
        problem = _("the CPU refused, its FID registers fault. Nothing changed");
    } else if (answer == FidSmi::ADDRESS_BAD) {
        problem = _("special cycle address not usable, nothing changed");
    } else {
        problem = _("unexpected answer ") + SmiAnswerText(answer);
    }
    ShowFidResult(problem);
    return false;
}

void TweaksPanel::RefreshFid() {
    unsigned long eax, edx;

    SelectFidMethod();
    if (fidActive == FID_METHOD_SMI) {
        RefreshFidSmi();
        return;
    }
    if (fidActive == FID_METHOD_DRIVER) {
        RefreshFidDriver();
        return;
    }

    if (isK7 && !fidControlFlag) {
        RefreshFidLocked();
        return;
    }

    // Registers only, a change needs the direct method from the settings
    bool direct = fidActive == FID_METHOD_DIRECT;
    fidGroup->GetStaticBox()->SetLabel(direct ? _("Multiplier (FID), direct MSR (unsafe)") : _("Multiplier (FID)"));
    textFidStart->SetToolTip(_("FID_VID_STATUS SFID [12:8]"));
    textFidMax->SetToolTip(_("FID_VID_STATUS MFID [20:16]"));
    choiceTargetFid->SetToolTip(_("Target multiplier. Values above the maximum (MFID) of the CPU are marked \"> max\"."));

    targetFids.clear();
    choiceTargetFid->Clear();

    bool readable = fidControlFlag && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx);
    EnableFidOptions(readable && direct, readable && direct, readable && direct);
    if (!readable) {
        if (isK7) cpuReference->RefreshClockEstimate();
        const cpu_info_t& cpu = cpuReference->GetCpuInfo();
        bool estimated = isK7 && cpu.frequency > 0 && cpu.multi > 0;
        textFidCurrent->SetValue(cpu.usedHwcr ? wxString::Format("%.1fx", cpu.multi) :
            estimated ? wxString::Format("~%.1fx", cpu.multi) : wxString("N/A"));
        textFidCurrent->SetToolTip(cpu.usedHwcr ? _("Desktop CPU multiplier from HWCR.") :
            _("Estimated using chipset FID and clock readings. CPU FID register unavailable."));
        if (isK7) {
            wxString why = _("CPUID advertises FID control.");
            // The chipset exposes only four FID bits. Show the code as
            // reported, without substituting it for the CPU's five-bit FID.
            if (cpu.fid < 16)
                why += wxString::Format(_(" Chipset FID: %Xh (4 bits)."), cpu.fid);
            why += cpu.usedHwcr ? _("\nMultiplier from HWCR. FID/VID status unavailable.") :
                _("\nMSR C0010042 unreadable. ~ indicates a clock estimate.");
            fidNote->SetLabel(direct ? why : fidUnavailable);
        }
        textFidStart->SetValue("N/A");
        textFidMax->SetValue("N/A");
        buttonApplyFid->Enable(false);
        return;
    }

    fidNote->SetLabel(direct ? normalFidNote : fidUnavailable);
    textFidCurrent->SetToolTip(_("FID_VID_STATUS CFID [4:0]"));
    int cfid = Utils::GetBits(eax, 0, 5);
    int sfid = Utils::GetBits(eax, 8, 5);
    int mfid = Utils::GetBits(eax, 16, 5);

    textFidCurrent->SetValue(wxString::Format("x%.1f", fid_codes[cfid] / 10.0));
    textFidStart->SetValue(wxString::Format("x%.1f", fid_codes[sfid] / 10.0));
    textFidMax->SetValue(wxString::Format("x%.1f", fid_codes[mfid] / 10.0));

    FillTargetFids(cfid, mfid);

}

// nForce2 FID_Change enable, distinct from the disconnect controls at 6Ch.
static bool EnableNorthbridgeFidChange() {
    const DWORD enable = 1UL << 28;
    DWORD id, value;
    if (!ReadPciConfigDwordEx(0, 0, &id) || id != 0x01E010DE ||
        !ReadPciConfigDwordEx(0, 0xE4, &value) || value == 0xFFFFFFFF)
        return false;
    if (value & enable)
        return true;
    return WritePciConfigDwordEx(0, 0xE4, value | enable) &&
           ReadPciConfigDwordEx(0, 0xE4, &value) && value != 0xFFFFFFFF && (value & enable);
}

// Linux pci_fixup_nforce2: preserve the disconnect controls and change only SYSTEM_IDLE_TIMEOUT.
bool TweaksPanel::ApplyIdleTimeout() {
    DWORD id, before, after;
    if (!ReadPciConfigDwordEx(0, 0, &id) || id != 0x01E010DE ||
        !ReadPciConfigDwordEx(0, 0x6C, &before) || before == 0xFFFFFFFF) {
        AppendFidLog("80 ns D0F0 6Ch before=unavailable (device or register check failed)");
        return false;
    }
    const DWORD target = (before & 0xFF00FFFFUL) | 0x00010000UL;
    if (!AppendFidLog(wxString::Format("%s 80 ns D0F0 6Ch before=%08lX target=%08lX",
            wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S"), before, target)))
        return false;

    const bool changed = before != target;
    const bool ok = !changed || WritePciConfigDwordEx(0, 0x6C, target);
    if (!ReadPciConfigDwordEx(0, 0x6C, &after) || after == 0xFFFFFFFF) {
        AppendFidLog("    80 ns D0F0 6Ch after=unavailable (readback failed)");
        return false;
    }
    return AppendFidLog(wxString::Format("    80 ns D0F0 6Ch after=%08lX (%s)", after,
            !ok ? "write failed" : after != target ? "readback mismatch" :
            changed ? "verified" : "already set")) && ok && after == target;
}

void TweaksPanel::OnApplyFidClick(wxCommandEvent& event) {
    if (!isK7) {
        return;
    }

    int selection = choiceTargetFid->GetSelection();
    if (selection == wxNOT_FOUND || selection >= (int)targetFids.size()) {
        return;
    }

    if (!fidControlFlag && !ApplyFidLocked(targetFids[selection])) {
        return;
    }
    if (fidActive == FID_METHOD_SMI) {
        ApplyFidSmi(targetFids[selection]);
        return;
    }
    if (fidActive == FID_METHOD_DRIVER) {
        ApplyFidDriver(targetFids[selection]);
        return;
    }
    if (fidActive != FID_METHOD_DIRECT) {
        return;
    }

    unsigned long statusEax, statusEdx;
    if (!ReadMsr(MSR_K7_FID_VID_STATUS, statusEax, statusEdx)) {
        wxMessageBox(_("Could not read FID_VID_STATUS."), _("Error"), wxOK | wxICON_ERROR, this);
        return;
    }

    int cfid = Utils::GetBits(statusEax, 0, 5);
    int cvid = Utils::GetBits(statusEdx, 0, 5);
    int targetFid = targetFids[selection];

    // SGTC is counted in FSB clocks
    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    int fsbMhz = cpuInfo.fsb > 0 ? (int)(cpuInfo.fsb + 0.5) : 100;
    unsigned long sgtc = (unsigned long)spinSgtc->GetValue() * fsbMhz;
    if (sgtc > FID_CTL_SGTC_MASK) {
        sgtc = FID_CTL_SGTC_MASK;
    }

    wxString msg;
    if (targetFid == cfid) {
        msg = wxString::Format(_("Target x%.1f is the current multiplier.\n"
                                 "This still runs a full FID change cycle (stop grant, PLL relock) at the same ratio,\n"
                                 "to test whether the change itself locks the system.\n\n"), fid_codes[cfid] / 10.0);
    } else {
        msg = wxString::Format(_("Change the multiplier from x%.1f to x%.1f?\n\n"), fid_codes[cfid] / 10.0, fid_codes[targetFid] / 10.0);
    }
    if (checkIdleTimeout->GetValue())
        msg += _("Set the NVIDIA idle timeout to 80 ns first. This does not prevent I/O corruption.\n");
    msg += _("This enables northbridge FID change (E4h bit 28). The standard transition can corrupt subsequent I/O even if the multiplier changes.\n"
             "The system may hard-lock and need a reset,\n"
             "unsaved work in other programs can be lost.\n\nContinue?");
    if (wxMessageBox(msg, _("Confirmation"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) {
        return;
    }

    if (checkIdleTimeout->GetValue() && !ApplyIdleTimeout()) {
        wxMessageBox(_("Could not verify or log the 80 ns idle timeout. Multiplier change cancelled. Check fidchange.log."),
                     _("Multiplier"), wxOK | wxICON_ERROR, this);
        return;
    }
    if (!EnableNorthbridgeFidChange()) {
        wxMessageBox(_("Could not verify nForce2 FID change enable (10DE:01E0, E4h bit 28). Multiplier change cancelled."),
                     _("Multiplier"), wxOK | wxICON_ERROR, this);
        return;
    }

    // Run on the first core at the highest priority for the whole sequence
    HANDLE thread = GetCurrentThread();
    DWORD_PTR oldAffinity = SetThreadAffinityMask(thread, 1);
    int oldPriority = GetThreadPriority(thread);
    SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);

    bool useClkCtl = checkClkCtl->GetValue();
    unsigned long clkEax = 0, clkEdx = 0;
    bool clkReadOk = ReadMsr(MSR_K7_CLK_CTL, clkEax, clkEdx);
    unsigned int d0f0_6c = Utils::ReadPciReg(Utils::MakePciAddress(0, 0, 0, 0x6C));
    unsigned int d0f0_f0 = Utils::ReadPciReg(Utils::MakePciAddress(0, 0, 0, 0xF0));
    wxString time = wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S");

    // Close and flush the log before writing the CPU MSRs
    wxString clkAfter = useClkCtl ? wxString::Format("%08lX:%08X", clkEdx, FID_CLK_CTL_VALUE) : wxString("unchanged");
    AppendFidLog(wxString::Format("%s CFID=%02X (x%.1f) target FID=%02X (x%.1f) CVID=%02X SGTC=%lu (%d us * %d MHz) "
                                  "CLK_CTL before=%s after=%s D0F0 6Ch=%08X F0h=%08X FIDctl=%d",
                                  time, cfid, fid_codes[cfid] / 10.0, targetFid, fid_codes[targetFid] / 10.0, cvid,
                                  sgtc, spinSgtc->GetValue(), fsbMhz,
                                  clkReadOk ? wxString::Format("%08lX:%08lX", clkEdx, clkEax) : wxString("N/A"),
                                  clkAfter, d0f0_6c, d0f0_f0, fidControlFlag ? 1 : 0));

    if (useClkCtl && clkReadOk) {
        bool clkWritten = Wrmsr(MSR_K7_CLK_CTL, FID_CLK_CTL_VALUE, clkEdx) != 0;
        unsigned long readEax = 0, readEdx = 0;
        bool ok = ReadMsr(MSR_K7_CLK_CTL, readEax, readEdx);
        AppendFidLog(wxString::Format("    CLK_CTL write %s, read back %s", clkWritten ? "ok" : "FAILED (Wrmsr returned 0)",
                                      ok ? (const char*)wxString::Format("%08lX:%08lX", readEdx, readEax).c_str() : "failed"));
    }

    WriteIoPortByte(FID_POST_PORT, FID_POST_BEFORE);

    // FID_VID_CTL from a fresh read: new FID, current VID, FIDC only
    unsigned long ctlEax = 0, ctlEdx = 0;
    bool written = false;
    bool ctlReadOk = ReadMsr(MSR_K7_FID_VID_CTL, ctlEax, ctlEdx);
    if (ctlReadOk) {
        ctlEax &= ~(FID_CTL_FID_MASK | FID_CTL_VID_MASK | FID_CTL_FIDC | FID_CTL_VIDC | FID_CTL_FIDCHGRATIO);
        ctlEax |= (targetFid & 0x1F) | ((cvid & 0x1F) << 8) | FID_CTL_FIDC;
        ctlEdx = sgtc & FID_CTL_SGTC_MASK;
        written = Wrmsr(MSR_K7_FID_VID_CTL, ctlEax, ctlEdx) != 0;
    }

    WriteIoPortByte(FID_POST_PORT, FID_POST_WRITTEN);

    unsigned long newEax = 0, newEdx = 0;
    bool readOk = ReadMsr(MSR_K7_FID_VID_STATUS, newEax, newEdx);

    WriteIoPortByte(FID_POST_PORT, FID_POST_DONE);

    wxString writeResult = !ctlReadOk ? wxString("not written (FID_VID_CTL read failed)")
                           : written ? wxString("written") : wxString("write FAILED (Wrmsr returned 0, #GP?)");

    if (readOk) {
        int newFid = Utils::GetBits(newEax, 0, 5);
        AppendFidLog(wxString::Format("    FID_VID_CTL %s %08lX:%08lX, new CFID=%02X (x%.1f) FID_VID_STATUS=%08lX:%08lX",
                                      writeResult, ctlEdx, ctlEax,
                                      newFid, fid_codes[newFid] / 10.0, newEdx, newEax));
    } else {
        AppendFidLog(wxString::Format("    FID_VID_CTL %s %08lX:%08lX, FID_VID_STATUS read failed",
                                      writeResult, ctlEdx, ctlEax));
    }

    SetThreadPriority(thread, oldPriority);
    if (oldAffinity != 0) {
        SetThreadAffinityMask(thread, oldAffinity);
    }

    RefreshData();

    if (!written) {
        wxMessageBox(wxString::Format(_("FID_VID_CTL %s.\nValue %08lX:%08lX, details in " FID_LOG_FILE_NAME "."),
                                      writeResult, ctlEdx, ctlEax), _("Error"), wxOK | wxICON_ERROR, this);
    }
}

void TweaksPanel::AddControls() {
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    AddVoltageControls(mainSizer);
    AddFidControls(mainSizer);

    // Tweaks
    wxStaticBoxSizer* tweaksGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("K7 MSR Tweaks"));

    for (size_t i = 0; i < COUNT_OF(tweakDefs); i++) {
        tweak_control_t tweak;
        tweak.def = &tweakDefs[i];
        tweak.savedState = false;
        tweak.supported = false;
        tweak.checkBox = new wxCheckBox(this, wxID_ANY, tweakDefs[i].label);
        tweak.checkBox->SetToolTip(wxString::Format("MSR %08X bit %d\n%s", tweakDefs[i].msr, tweakDefs[i].bit, tweakDefs[i].tooltip));
        tweak.checkBox->Bind(wxEVT_CHECKBOX, &TweaksPanel::OnCheckBoxClick, this);

        tweaksGroupSizer->Add(tweak.checkBox, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);
        tweaks.push_back(tweak);
    }

    wxStaticText* note = new wxStaticText(this, wxID_ANY,
                                          isK7 ? _("Changes are written with Apply and are lost after a reboot.")
                                               : _("Not a K7 CPU, MSR tweaks are disabled."));
    tweaksGroupSizer->Add(note, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    mainSizer->Add(tweaksGroupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);

    SetSizerAndFit(mainSizer);

}

void TweaksPanel::RefreshData() {
    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    unsigned long eax, edx;

    RefreshVoltage();
    RefreshFid();

    // Tweaks
    for (size_t i = 0; i < tweaks.size(); i++) {
        tweak_control_t& tweak = tweaks[i];
        bool readOk = ReadMsr(tweak.def->msr, eax, edx);

        tweak.supported = isK7 && readOk && tweak.def->isSupported(cpuInfo, eax, edx);

        bool bit = readOk ? GetBit(eax, edx, tweak.def->bit) : false;
        tweak.savedState = tweak.def->inverted ? !bit : bit;

        tweak.checkBox->SetValue(readOk ? tweak.savedState : false);
        tweak.checkBox->Enable(tweak.supported);
        UpdateHighlight(tweak);
    }

}

bool TweaksPanel::Apply() {
    bool result = true;
    unsigned long eax, edx;

    if (!ApplyVoltage()) {
        result = false;
    }

    for (size_t i = 0; i < tweaks.size(); i++) {
        tweak_control_t& tweak = tweaks[i];
        bool checked = tweak.checkBox->GetValue();

        if (!tweak.supported || checked == tweak.savedState) {
            continue;
        }

        // Read-modify-write, only the selected bit is changed
        if (!ReadMsr(tweak.def->msr, eax, edx)) {
            result = false;
            continue;
        }

        unsigned int bitValue = (tweak.def->inverted ? !checked : checked) ? 1 : 0;

        if (tweak.def->bit < 32) {
            eax = Utils::SetBits(eax, tweak.def->bit, 1, bitValue);
        } else {
            edx = Utils::SetBits(edx, tweak.def->bit - 32, 1, bitValue);
        }

        if (Wrmsr(tweak.def->msr, eax, edx) == 0) {
            result = false;
        }
    }

    RefreshData();

    if (!result) {
        wxMessageBox(_("Could not apply one or more values."), _("Error"), wxOK | wxICON_ERROR, this);
    }

    return result;
}

void TweaksPanel::UpdateHighlight(tweak_control_t& tweak) {
    bool changed = tweak.supported && tweak.checkBox->GetValue() != tweak.savedState;
    SetChangedFont(tweak.checkBox, changed);
}

// Changed values are shown in bold (custom background colours on native
// controls caused a crash on exit with wxWidgets 3.0)
void TweaksPanel::SetChangedFont(wxWindow* window, bool changed) {
    wxFont font = GetFont();
    font.SetWeight(changed ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL);
    window->SetFont(font);
}

void TweaksPanel::OnCheckBoxClick(wxCommandEvent& event) {
    for (size_t i = 0; i < tweaks.size(); i++) {
        if (tweaks[i].checkBox == event.GetEventObject()) {
            UpdateHighlight(tweaks[i]);
            break;
        }
    }
}
