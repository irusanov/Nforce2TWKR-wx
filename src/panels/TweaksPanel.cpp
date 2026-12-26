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
      lockedPort(0),
      debugPort(0),
      debugSaved(-1),
      debugLogged(false),
      debugNote(NULL),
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
    fidControlFlag = FidUsable();

    // OnPageChanged refreshes this panel when the CPU tab is first selected.
    AddControls();
    choiceVcore->Disable();
}

// CPUID alone is not enough: after a microcode update it reports FID control, but the
// registers fault again if MobilDebug bit 4 is cleared
bool TweaksPanel::FidUsable() {
    unsigned long eax, edx;
    return FidControl::Supported() && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx);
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
                           "Used by the fidchg.sys method."));
    buttonApplyFid = new wxButton(this, wxID_ANY, _("Apply"));
    buttonApplyFid->Bind(wxEVT_BUTTON, &TweaksPanel::OnApplyFidClick, this);

    grid->Add(new wxStaticText(this, wxID_ANY, _("Target")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(choiceTargetFid, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(new wxStaticText(this, wxID_ANY, _("SGTC (us)")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(spinSgtc, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(buttonApplyFid, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    groupSizer->Add(grid, 0, wxEXPAND | wxTOP | wxBOTTOM, TWEAKS_PANEL_ROW_SPACING + 1);

    checkIdleTimeout = new wxCheckBox(this, wxID_ANY, _("Apply NVIDIA 80 ns idle timeout workaround"));
    checkIdleTimeout->SetValue(false);
    checkIdleTimeout->Hide();            // no method uses it, the sizer skips hidden controls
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
    fidNote = new wxStaticText(this, wxID_ANY, noteText);
    groupSizer->Add(fidNote, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    if (!fidControlFlag) {
        choiceTargetFid->Enable(false);
        spinSgtc->Enable(false);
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

    SmiPort::Source source = SmiPort::NotFound;
    bool ami = SmiPort::IsAmiBios();
    fidSmiPort = SmiPort::Find(source, ami);

    // MCP LPC bridge PM base. Only documented for the first nForce, so it is logged but not used.
    DWORD lpc = FindPciDeviceById(0x10DE, 0x0060, 0), pmBase = 0;
    bool pmBaseOk = lpc != 0xFFFFFFFF && ReadPciConfigDwordEx(lpc, 0x10, &pmBase);

    // Logged before the first write to the port
    wxString line = wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") + " BIOS SMI ";
    AppendFidLog(line + (fidSmiPort ? wxString::Format("port: %04Xh (%s)", fidSmiPort,
                                                       source == SmiPort::Acpi ? "ACPI FADT" : "blind probe")
                                    : wxString(ami ? "port: not found or AMI BIOS without nForce2" : "port: not found")) +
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
    EnableFidOptions(true, false);

    fidGroup->GetStaticBox()->SetLabel(wxString::Format(_("Multiplier (FID) via BIOS SMI (%04Xh, %s)"), fidSmiPort, fidSmiSource));
    textFidCurrent->SetToolTip(_("Current FID reported by the BIOS SMI handler"));
    textFidStart->SetToolTip(_("Startup FID reported by the BIOS SMI handler"));
    textFidMax->SetToolTip(_("Maximum FID reported by the BIOS SMI handler"));
    choiceTargetFid->SetToolTip(_("Target multiplier. Current BIOS handlers can also go above the CPU maximum, older ones stop there.\n"
                                  "Nothing stops a multiplier that is too high for the CPU."));

    fidNote->SetLabel(_("The BIOS SMI handler changes the multiplier.\n") +
                      (fidStatus.empty() ? wxString(_("Every request is logged to " FID_LOG_FILE_NAME " next to the exe."))
                                         : fidStatus));
}

void TweaksPanel::ApplyFidSmi(int targetFid) {
    int before = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);
    bool same = before == targetFid;

    // Log first: closed and flushed before the SMI is triggered
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                 wxString::Format(" BIOS SMI request: current=%s (%s) target FID=%02Xh (%s)%s",
                                  SmiAnswerText(before), FidText(before), targetFid, FidText(targetFid),
                                  same ? " forced" : ""));

    int answer = FidSmi::Switch(fidSmiPort, targetFid, same);
    if (answer == FidSmi::LAG_FAILED) {
        StopAfterLag();
        return;
    }

    // Without an SMI the data port would still hold the request, so ask again
    int now = FidSmi::Call(fidSmiPort, FidSmi::QUERY_CURRENT);

    wxString problem;
    if (answer == FidSmi::BAD_REQUEST) {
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

// Southbridge writes are shifted now. No port access, no refresh and no log, a write could damage the disk.
void TweaksPanel::StopAfterLag() {
    EnableFidOptions(false, false);
    wxMessageBox(_("I/O lag after the change.\nPress the reset button now, do not shut down Windows."),
                 _("Multiplier"), wxOK | wxICON_ERROR, this);
}

// target: list and Apply. sgtc: stop grant timeout.
void TweaksPanel::EnableFidOptions(bool target, bool sgtc) {
    choiceTargetFid->Enable(target);
    buttonApplyFid->Enable(target);
    spinSgtc->Enable(sgtc);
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
                                      "NB=%08lX E0=%08lX E4=%08lX lag=%lu FID access=%lu max FID=%02lXh microcode: %s",
                                      status.interfaceVersion, status.armMode, status.cr4, status.cpuidSignature,
                                      status.cpuidPower, status.fidVidHigh, status.fidVidLow, status.upperAddress,
                                      status.specialCycleBase, status.northbridgeId, status.northbridgeE0,
                                      status.northbridgeE4, status.lag, status.fidAccess, status.maxFid,
                                      FidChg::MicrocodeText(status.microcode)));
        const char* reason = FidChg::Problem(status);
        if (!reason) {
            // With the microcode update of the driver a locked CPU reports FID control from now on
            fidControlFlag = FidUsable();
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
    choiceTargetFid->SetToolTip(_("Target multiplier. fidchg.sys refuses the marked ones: below 5x (< min) and above its limit (> max).\n"
                                  "The limit is the CPU maximum, or 24x on a locked CPU and with \"Remove maximum multiplier limit\" set.\n"
                                  "The BIOS SMI method accepts multipliers below 5x."));
    fidGroup->GetStaticBox()->SetLabel(_("Multiplier (FID) via fidchg.sys"));

    if (ok) {
        FillTargetFids(current, FidSmi::IsFid(status.maxFid) ? (int)status.maxFid : max, FidChg::MIN_RATIO);
    } else {
        targetFids.clear();
        choiceTargetFid->Clear();
    }

    // With a lag every further southbridge write goes wrong, only a reset helps
    bool usable = ok && status.lag == 0;
    EnableFidOptions(usable, usable);

    wxString note = !ok ? wxString(fidDriver.Error())
                    : wxString::Format(status.lag ? _("I/O lag %lu: press the reset button.") : _("I/O lag: %lu"), status.lag);
    if (ok && status.lag == 0 && status.fidAccess == FidChg::FID_DEBUG) {
        note += _(", locked CPU opened by fidchg.sys");
        if (status.microcode != FidChg::UCODE_LOADED) {
            textFidCurrent->SetToolTip(wxString::Format(_("Read by fidchg.sys. CPU-Z keeps showing the startup multiplier.\nMicrocode update: %s."),
                                                        FidChg::MicrocodeText(status.microcode)));
        }
        // The other tabs calculate the FSB from it
        cpuReference->SetDriverFid(current);
        cpuReference->RefreshClockEstimate();
    }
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
        EnableFidOptions(false, false);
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
        SelectFidMethod();
        RefreshDebugBits();
        RefreshFid();
    }
}

// Why the BIOS can't attempt a change on a locked CPU, empty if it can
static wxString AttemptProblem(FidSmi::AttemptSupport support) {
    return support == FidSmi::HandlerTooOld ? _("The BIOS multiplier patch is too old for a locked CPU.") :
           support == FidSmi::PortFailed ? _("SMI port access failed.") :
           support == FidSmi::NoHandler ? _("The CPU is locked and the BIOS has no multiplier patch.") : wxString();
}

// Looks for a BIOS handler that works on a locked CPU. Such a CPU faults on the FID MSRs, which hangs
// the first handler versions. CheckAttempt is safe with all of them, the usual queries are not.
void TweaksPanel::DetectLockedSmi() {
    SmiPort::Source source = SmiPort::NotFound;
    bool ami = SmiPort::IsAmiBios();
    WORD port = SmiPort::Find(source, ami);

    // Logged before the first write to the port
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") + " locked CPU, BIOS SMI port " +
                 (ami && !port ? wxString("not found or AMI BIOS without nForce2") :
                  wxString::Format("%04Xh (%s)", port, SmiPort::SourceName(source))));

    FidSmi::AttemptSupport support = port ? FidSmi::CheckAttempt(port) : FidSmi::NoHandler;
    fidControlFlag = FidUsable();
    if (fidControlFlag) {
        AppendFidLog("    the CPU reports FID control now");
        return;
    }
    if (support == FidSmi::Supported) {
        lockedPort = port;
    }
    lockedProblem = AttemptProblem(support);

    unsigned long patch = 0, high = 0, eax = 0, edx = 0;
    bool patchOk = ReadMsr(MSR_K7_PATCH_LEVEL, patch, high);
    bool statusOk = ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx);
    AppendFidLog(wxString::Format("    CPUID FID control=%d microcode=%s FID_VID_STATUS=%s", FidControl::Supported() ? 1 : 0,
                                  patchOk ? wxString::Format("%08lX", patch) : wxString("N/A"),
                                  statusOk ? wxString::Format("%08lX:%08lX", edx, eax) : wxString("not readable")));
    AppendFidLog("    " + (lockedPort ? wxString("handler supports locked CPUs") : lockedProblem));
}

// Finds the method to use for the setting
void TweaksPanel::SelectFidMethod() {
    // A locked CPU can get FID control later: from the BIOS, fidchg.sys or MobilDebug bit 4
    if (fidMethodReady && fidActive == FID_METHOD_AUTO && !fidControlFlag && FidUsable()) {
        fidMethodReady = false;
    }
    if (fidMethodReady || !isK7) {
        return;
    }
    fidMethodReady = true;
    fidActive = FID_METHOD_AUTO;
    fidUnavailable.clear();
    fidDriver.Close();
    fidControlFlag = FidUsable();
    lockedPort = 0;
    lockedProblem.clear();

    if (!fidControlFlag) {
        AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                     wxString::Format(" CPUID=%08X without FID control: BIOS SMI only by confirmed attempts, fidchg.sys 1.1.0 or newer",
                                      cpuReference->GetCpuInfo().cpuid));
    }

    if (fidMethod != FID_METHOD_DRIVER) {
        // A current handler may give the CPU FID control with its first command
        if (!fidControlFlag) {
            DetectLockedSmi();
        }
        if (fidControlFlag) {
            DetectFidSmi();
            if (fidSmiPresent) {
                fidActive = FID_METHOD_SMI;
                return;
            }
            fidUnavailable = _("BIOS SMI handler not found.");
        } else {
            if (lockedPort) {
                return;         // RefreshFidLocked and ApplyFidLocked
            }
            fidUnavailable = lockedProblem;
        }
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

// Shows the tab without a FID request. The FID MSRs are only read if MobilDebug bit 4 has opened them.
void TweaksPanel::RefreshFidLocked() {
    cpuReference->RefreshClockEstimate();
    const cpu_info_t& cpu = cpuReference->GetCpuInfo();
    textFidCurrent->SetValue(cpu.multi <= 0 ? wxString("N/A") : wxString::Format(cpu.usedHwcr ? "x%.1f" : "~x%.1f", cpu.multi));
    textFidCurrent->SetToolTip(cpu.usedHwcr ? _("Startup multiplier from HWCR") : _("Estimated from the clocks"));
    textFidStart->SetValue("N/A");
    textFidMax->SetValue("N/A");

    int current = LockedFid();
    unsigned long eax, edx;
    if (debugSaved >= 0 && (debugSaved & 1 << 4) && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx)) {
        current = Utils::GetBits(eax, 0, 5);
        textFidCurrent->SetValue(FidText(current));
        textFidStart->SetValue(FidText(Utils::GetBits(eax, 8, 5)));
        textFidMax->SetValue(FidText(Utils::GetBits(eax, 16, 5)));
        textFidCurrent->SetToolTip(_("FID_VID_STATUS CFID [4:0], opened by MobilDebug bit 4"));
        textFidStart->SetToolTip(_("FID_VID_STATUS SFID [12:8], opened by MobilDebug bit 4"));
        textFidMax->SetToolTip(_("FID_VID_STATUS MFID [20:16], opened by MobilDebug bit 4"));
    }

    FillTargetFids(current, -1);
    EnableFidOptions(fidUnavailable.empty(), false);
    choiceTargetFid->SetToolTip(_("Target multiplier. Not every locked CPU takes it."));
    fidGroup->GetStaticBox()->SetLabel(_("Multiplier (FID), locked CPU"));
    if (!fidUnavailable.empty()) {
        fidNote->SetLabel(fidUnavailable);
        return;
    }
    fidNote->SetLabel(_("CPU reports no multiplier control (locked).\n") +
                      (fidStatus.empty() ? wxString(_("A change needs the current BIOS multiplier patch, older versions hang the system.")) : fidStatus));
}

// Attempt on a CPU without FID control, through the BIOS SMI handler
void TweaksPanel::ApplyFidLocked(int targetFid) {
    wxString time = wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S");
    fidStatus = wxString::Format(_("Requested %s, FID %02Xh"), FidText(targetFid), targetFid);

    if (wxMessageBox(wxString::Format(_("The CPU reports no multiplier control (locked).\n"
                                        "With the current BIOS multiplier patch setting %s can work, it did on one locked CPU so far.\n"
                                        "With an older patch it hangs the system. Save your work first.\n\nTry it?"), FidText(targetFid)),
                     _("Confirmation"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) {
        fidStatus.clear();
        return;
    }

    WORD port = lockedPort;
    bool same = targetFid == LockedFid();
    AppendFidLog(time + wxString::Format(" attempt on a locked CPU, BIOS SMI port %04Xh: target FID=%02Xh (%s)%s",
                                         port, targetFid, FidText(targetFid), same ? " forced" : ""));
    if (!port) {
        ShowFidResult(_("SMI port not found, nothing sent"));
        return;
    }

    // Safe with every handler version, the attempt itself is only sent to one that supports it
    FidSmi::AttemptSupport support = FidSmi::CheckAttempt(port);
    if (support != FidSmi::Supported) {
        ShowFidResult(AttemptProblem(support));
        return;
    }

    AppendFidLog("    handler supports attempts, sending");
    int answer = FidSmi::Attempt(port, targetFid, same);
    if (answer == FidSmi::LAG_FAILED) {
        StopAfterLag();
        return;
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

    // No usable method, registers only
    fidGroup->GetStaticBox()->SetLabel(_("Multiplier (FID)"));
    textFidStart->SetToolTip(_("FID_VID_STATUS SFID [12:8]"));
    textFidMax->SetToolTip(_("FID_VID_STATUS MFID [20:16]"));
    choiceTargetFid->SetToolTip(_("Target multiplier. Values above the maximum (MFID) of the CPU are marked \"> max\"."));

    targetFids.clear();
    choiceTargetFid->Clear();

    bool readable = fidControlFlag && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx);
    EnableFidOptions(false, false);
    if (!readable) {
        if (isK7) cpuReference->RefreshClockEstimate();
        const cpu_info_t& cpu = cpuReference->GetCpuInfo();
        bool estimated = isK7 && cpu.frequency > 0 && cpu.multi > 0;
        textFidCurrent->SetValue(cpu.usedHwcr ? wxString::Format("%.1fx", cpu.multi) :
            estimated ? wxString::Format("~%.1fx", cpu.multi) : wxString("N/A"));
        textFidCurrent->SetToolTip(cpu.usedHwcr ? _("Desktop CPU multiplier from HWCR.") :
            _("Estimated using chipset FID and clock readings. CPU FID register unavailable."));
        if (isK7) {
            fidNote->SetLabel(fidUnavailable);
        }
        textFidStart->SetValue("N/A");
        textFidMax->SetValue("N/A");
        buttonApplyFid->Enable(false);
        return;
    }

    fidNote->SetLabel(fidUnavailable);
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
// Not used by the current methods.
static bool __attribute__((unused)) EnableNorthbridgeFidChange() {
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

    if (fidActive == FID_METHOD_SMI) {
        ApplyFidSmi(targetFids[selection]);
    } else if (fidActive == FID_METHOD_DRIVER) {
        ApplyFidDriver(targetFids[selection]);
    } else if (!fidControlFlag && lockedPort) {
        ApplyFidLocked(targetFids[selection]);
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
    AddDebugControls(tweaksGroupSizer);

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
    SelectFidMethod();
    RefreshDebugBits();     // before the multiplier, a locked CPU shows its registers only with bit 4 set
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

    if (!ApplyDebugBits()) {
        result = false;
    }

    RefreshData();

    if (!result) {
        wxMessageBox(_("Could not apply one or more values."), _("Error"), wxOK | wxICON_ERROR, this);
    }

    return result;
}

// ---------------------------------------------------------------------------
// MobilDebug (MSR C0011014h), through the BIOS SMI handler
// ---------------------------------------------------------------------------

struct debug_bit_def_t {
    int bit;
    const char* label;
    const char* tooltip;
};

static const debug_bit_def_t debugBitDefs[] = {
    { 3, "Remove maximum multiplier limit",
      "Lets the CPU go above its own maximum multiplier. The reported maximum stays the same.\n"
      "The current BIOS patch sets it when Windows starts, and for a multiplier above the maximum." },
    { 4, "Unlock multiplier registers",
      "Opens the FID registers C0010041h and C0010042h on a CPU without multiplier control.\n"
      "Shows the startup and maximum multiplier of a locked CPU. Changing it needs the current BIOS multiplier patch or fidchg.sys 1.1.0.\n"
      "The current BIOS patch sets it when Windows starts." },
    { 1, "MobilDebug bit 1 (experimental)", "The function is unknown." },
    { 2, "MobilDebug bit 2 (experimental)", "The function is unknown." },
};

void TweaksPanel::AddDebugControls(wxSizer* groupSizer) {
    for (size_t i = 0; i < COUNT_OF(debugBitDefs); i++) {
        debug_control_t control;
        control.bit = debugBitDefs[i].bit;
        control.checkBox = new wxCheckBox(this, wxID_ANY, debugBitDefs[i].label);
        control.tooltip = wxString::Format("MSR C0011014 bit %d\n%s", control.bit, debugBitDefs[i].tooltip);
        control.checkBox->Bind(wxEVT_CHECKBOX, &TweaksPanel::OnDebugCheckBoxClick, this);

        groupSizer->Add(control.checkBox, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);
        debugControls.push_back(control);
    }

    // Two lines are kept free for the reason, the window doesn't grow later
    debugNote = new wxStaticText(this, wxID_ANY, "\n", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
    groupSizer->Add(debugNote, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);
}

void TweaksPanel::RefreshDebugBits() {
    unsigned long eax, edx;
    debugSaved = -1;
    debugProblem.clear();
    if (!isK7) {
        debugProblem = _("Not a K7 CPU.");
    } else if (fidControlFlag) {
        debugPort = fidSmiPresent ? fidSmiPort : 0;
        if (!debugPort) {
            debugProblem = fidMethod == FID_METHOD_DRIVER ? _("Not available with the fidchg.sys method.")
                                                          : _("BIOS SMI handler not found.");
        }
    } else {
        debugPort = lockedPort;
        if (!debugPort) {
            debugProblem = fidMethod == FID_METHOD_DRIVER ? _("Not available with the fidchg.sys method.") : lockedProblem;
        }
    }

    if (debugPort) {
        if (!debugLogged) {
            // Logged before the first request
            AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                         wxString::Format(" MobilDebug: read, BIOS SMI port %04Xh", debugPort));
        }
        int answer = FidSmi::Call(debugPort, FidSmi::DEBUG_READ);
        debugSaved = FidSmi::DebugBits(answer);
        if (debugSaved < 0) {
            debugProblem = answer < 0 ? _("SMI port access failed.") :
                           answer == FidSmi::CPU_REFUSED ? _("The CPU refuses access to the MobilDebug register.") :
                           _("Needs a BIOS with the current multiplier patch of nForce2 BIOS Studio.");
        }
        if (!debugLogged) {
            debugLogged = true;
            AppendFidLog("    answer=" + SmiAnswerText(answer) + (debugSaved < 0 ? ", " + debugProblem : wxString()));
        }
    }
    // The Info and Chipset tabs then show the current multiplier instead of the startup one
    bool opened = debugSaved >= 0 && (debugSaved & 1 << 4);
    cpuReference->SetFidOpened(fidControlFlag || opened);

    // A CPU that reports FID control only through a microcode update needs bit 4. Without it
    // every program that trusts CPUID, the SMI handler included, faults on the registers.
    bool keepOpened = opened && fidControlFlag && ReadMsr(MSR_K7_PATCH_LEVEL, eax, edx) && eax != 0;

    for (size_t i = 0; i < debugControls.size(); i++) {
        debug_control_t& control = debugControls[i];
        control.checkBox->SetValue(debugSaved >= 0 && (debugSaved >> control.bit & 1));
        control.checkBox->Enable(debugSaved >= 0 && !(keepOpened && control.bit == 4));
        control.checkBox->SetToolTip(control.tooltip);
        UpdateDebugHighlight(control);
    }

    // Windows shows no tooltip for a disabled checkbox
    debugNote->SetLabel(!debugProblem.empty() ? _("MobilDebug bits not available:\n") + debugProblem :
                        keepOpened ? wxString(_("The registers stay unlocked until a reset,\nthe loaded microcode update needs them."))
                                   : wxString());
}

bool TweaksPanel::ApplyDebugBits() {
    if (debugSaved < 0) {
        return true;
    }

    int mask = 0, bits = 0;
    for (size_t i = 0; i < debugControls.size(); i++) {
        int bit = 1 << debugControls[i].bit;
        int value = debugControls[i].checkBox->GetValue() ? bit : 0;
        if (value != (debugSaved & bit)) {
            mask |= bit;
            bits |= value;
        }
    }
    if (!mask) {
        return true;
    }

    // Log first: closed and flushed before the write
    AppendFidLog(wxDateTime::Now().Format("%Y-%m-%d %H:%M:%S") +
                 wxString::Format(" MobilDebug: %02Xh, set bits %02Xh to %02Xh", debugSaved, mask, bits));
    int after = FidSmi::WriteDebug(debugPort, mask, bits);
    bool ok = after >= 0 && (after & mask) == bits;
    AppendFidLog((after < 0 ? wxString("    no valid answer") : wxString::Format("    now %02Xh", after)) +
                 (ok ? "" : ", failed"));
    return ok;
}

void TweaksPanel::UpdateDebugHighlight(debug_control_t& control) {
    SetChangedFont(control.checkBox, debugSaved >= 0 && control.checkBox->GetValue() != ((debugSaved >> control.bit & 1) != 0));
}

void TweaksPanel::OnDebugCheckBoxClick(wxCommandEvent& event) {
    for (size_t i = 0; i < debugControls.size(); i++) {
        if (debugControls[i].checkBox == event.GetEventObject()) {
            UpdateDebugHighlight(debugControls[i]);
            break;
        }
    }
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
