/***************************************************************
 * Name:      Nforce2TWKRMain.cpp
 * Purpose:   Code for Application Frame
 * Author:    Ivan Rusanov (ivan.b.rusanov@gmail.com)
 * Created:   2024-01-24
 * Copyright: Ivan Rusanov (https://github.com/irusanov)
 * License:
 **************************************************************/

#include <windows.h>
#include "Nforce2TWKRMain.h"
#include <wx/aboutdlg.h>
#include <wx/intl.h>
#include <wx/string.h>
#include <wx/display.h>
#include "ols/OlsApiInit.h"
#include "dialogs/ProfilePreloadWindow.h"
#include "dialogs/ProfileSaveWindow.h"
#include "dialogs/SettingsWindow.h"
#include "dialogs/ValidationBotWindow.h"
#include "Registers.h"

//helper functions
enum wxbuildinfoformat {
    short_f, long_f
};

wxString wxbuildinfo(wxbuildinfoformat format) {
    wxString wxbuild(wxVERSION_STRING);

    if(format == long_f) {
#if defined(__WXMSW__)
        wxbuild << _T("-Windows");
#elif defined(__UNIX__)
        wxbuild << _T("-Linux");
#endif

#if wxUSE_UNICODE
        wxbuild << _T("-Unicode build");
#else
        wxbuild << _T("-ANSI build");
#endif // wxUSE_UNICODE
    }

    return wxbuild;
}

// IDs
const long Nforce2TWKRFrame::MENU_QUIT_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_ABOUT_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_SETTINGS_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_REFRESH_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_PROFILE_SAVE_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_PROFILE_LOAD_ID = wxNewId();
const long Nforce2TWKRFrame::MENU_BOT_ID = wxNewId();
const long Nforce2TWKRFrame::STATUSBAR_ID = wxNewId();

// Static events, add menus here
BEGIN_EVENT_TABLE(Nforce2TWKRFrame, wxFrame)
    EVT_MENU(MENU_QUIT_ID, Nforce2TWKRFrame::OnQuit)
    EVT_MENU(MENU_ABOUT_ID, Nforce2TWKRFrame::OnAbout)
    EVT_MENU(MENU_SETTINGS_ID, Nforce2TWKRFrame::OnOpenSettings)
    EVT_MENU(MENU_REFRESH_ID, Nforce2TWKRFrame::OnRefreshButtonClick)
    EVT_MENU(MENU_PROFILE_SAVE_ID, Nforce2TWKRFrame::OnProfileSaveMenuClick)
    EVT_MENU(MENU_PROFILE_LOAD_ID, Nforce2TWKRFrame::OnProfileLoadMenuClick)
    EVT_MENU(MENU_BOT_ID, Nforce2TWKRFrame::OnBotMenuClick)
    EVT_BUTTON(wxID_REFRESH, Nforce2TWKRFrame::OnRefreshButtonClick)
    EVT_BUTTON(wxID_APPLY, Nforce2TWKRFrame::OnApplyButtonClick)
    EVT_NOTEBOOK_PAGE_CHANGED(wxID_ANY, Nforce2TWKRFrame::OnPageChanged)
    EVT_ICONIZE(Nforce2TWKRFrame::OnIconize)
    EVT_MOVE(Nforce2TWKRFrame::OnMove)
    EVT_CLOSE(Nforce2TWKRFrame::OnClose)
END_EVENT_TABLE()

// ---------------------------------------------------------------------------
// Tray icon
// ---------------------------------------------------------------------------

static const long TRAY_MENU_SHOW_ID = wxNewId();
static const long TRAY_MENU_EXIT_ID = wxNewId();

AppTrayIcon::AppTrayIcon(Nforce2TWKRFrame* frame) : m_frame(frame) {
    Bind(wxEVT_TASKBAR_LEFT_DCLICK, &AppTrayIcon::OnLeftDoubleClick, this);
    Bind(wxEVT_MENU, &AppTrayIcon::OnMenuShow, this, TRAY_MENU_SHOW_ID);
    Bind(wxEVT_MENU, &AppTrayIcon::OnMenuExit, this, TRAY_MENU_EXIT_ID);
}

wxMenu* AppTrayIcon::CreatePopupMenu() {
    wxMenu* menu = new wxMenu();
    menu->Append(TRAY_MENU_SHOW_ID, _T("Show"));
    menu->AppendSeparator();
    menu->Append(TRAY_MENU_EXIT_ID, _T("Exit"));
    return menu;
}

void AppTrayIcon::OnLeftDoubleClick(wxTaskBarIconEvent& event) {
    m_frame->RestoreFromTray();
}

void AppTrayIcon::OnMenuShow(wxCommandEvent& event) {
    m_frame->RestoreFromTray();
}

void AppTrayIcon::OnMenuExit(wxCommandEvent& event) {
    m_frame->Close(true);
}

Nforce2TWKRFrame::Nforce2TWKRFrame(wxWindow* parent, wxWindowID id): cpu(NULL), currentPageIndex(-1), isClosing(false) {
    if(!InitOpenLibSys(&m_hOpenLibSys)) {
        wxMessageBox(_T("Error initializing OpenLibSys"), _T("Error"), wxOK_DEFAULT | wxICON_ERROR);
        exit(-1);
    }

    if(GetDllStatus() != 0x0) {
        wxMessageBox(_T("Error loading WinRing.dll"), _T("Error"), wxOK_DEFAULT | wxICON_ERROR);
        DeinitOpenLibSys(&m_hOpenLibSys);
        exit(-1);
    }

    try {
        cpu = new Cpu();
    } catch (const char* s) {
        wxMessageBox(wxString(s), _T("Error"), wxOK_DEFAULT | wxICON_ERROR);
        DeinitOpenLibSys(&m_hOpenLibSys);
        exit(-1);
    }

    wxFont font = this->GetFont();
    font.SetFaceName(_T("Tahoma"));
    font.SetPointSize(8);
    this->SetFont(font);

    settings.Load();
    profiles.Init();

    // App icon
    Nforce2TWKRFrame::appIcon = wxIcon("MAINICON", wxBITMAP_TYPE_ICO_RESOURCE, -1, -1);
    Nforce2TWKRFrame::appIcon16x16 = wxIcon("MAINICON", wxBITMAP_TYPE_ICO_RESOURCE, 16, 16);
    Nforce2TWKRFrame::appIcon48x48 = wxIcon("MAINICON", wxBITMAP_TYPE_ICO_RESOURCE, 48, 48);

    // The tray icon is only shown while minimized to tray
    trayIcon = new AppTrayIcon(this);

    // Create main frame and menu bar
    Create(parent, id, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxDEFAULT_FRAME_STYLE & ~(wxRESIZE_BORDER | wxMAXIMIZE_BOX), _T("id"));
    SetIcon(appIcon16x16);
    //SetClientSize(wxSize(380, 478));
    SetMaxClientSize(wxSize(380, -1));
    SetTitle(_("NForce2 TWKR " + Utils::GetAppVersion()));

    // MainPanel
    mainTabs = new wxNotebook(this, wxID_ANY);
    mainTabs->SetDoubleBuffered(true);

    wxColor bgColor = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE);
    if (bgColor.IsOk()) {
        SetBackgroundColour(bgColor);
    }

    dramPanel = new DramPanel(mainTabs);
    chipsetPanel = new ChipsetPanel(mainTabs, cpu);
    tweaksPanel = new TweaksPanel(mainTabs, cpu);
    tweaksPanel->SetFidMethod(settings.MultiplierMethod);
    infoPanel = new InfoPanel(mainTabs, cpu);

    mainTabs->AddPage(dramPanel, _T("DRAM"), true);
    mainTabs->AddPage(chipsetPanel, _T("Chipset"));
    mainTabs->AddPage(tweaksPanel, _T("CPU"));
    mainTabs->AddPage(infoPanel, _T("Info"));

    // Set mainTabs as the main sizer for the frame
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
    mainSizer->Add(mainTabs, 1, wxEXPAND | wxALL, 1);

    // Buttons
    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);
    buttonSizer->AddStretchSpacer();
    wxButton* refreshButton = new wxButton(this, wxID_REFRESH, "Refresh");
    buttonSizer->Add(refreshButton, 0, wxRIGHT | wxLEFT, 2);
    wxButton* applyButton = new wxButton(this, wxID_APPLY, "Apply");
    refreshButton->SetDefault();
    buttonSizer->Add(applyButton, 0);
    mainSizer->Add(buttonSizer, 0, wxEXPAND | wxALL, 2);

    // MenuBar
    wxMenuBar* menuBar = new wxMenuBar();

    // File menu
    wxMenu* menuFile = new wxMenu();
    menuFile->Append(MENU_PROFILE_LOAD_ID, _T("Open Profile\tCtrl+O"), _T("Open saved profile"));
    menuFile->Append(MENU_PROFILE_SAVE_ID, _T("Save Profile\tCtrl+S"), _T("Save current settings to a profile"));
    menuFile->Append(MENU_REFRESH_ID, _T("Refresh\tF5"), _T("Reload settings"));
    menuFile->AppendSeparator();
    menuFile->Append(MENU_QUIT_ID, _T("Exit"), _T("Close the application"));
    menuBar->Append(menuFile, _T("&File"));

    // Tools menu
    wxMenu* menuTools = new wxMenu();
    menuTools->Append(new wxMenuItem(menuTools, MENU_SETTINGS_ID, _T("Options\tCtrl+P"), _T("Open settings dialog"), wxITEM_NORMAL));
    menuTools->Append(new wxMenuItem(menuTools, MENU_BOT_ID, _T("Auto Validation Bot\tCtrl+B"), _T("Open Auto Validation Bot"), wxITEM_NORMAL));
    menuBar->Append(menuTools, _T("&Tools"));

    // Help menu
    wxMenu* menuHelp = new wxMenu();
    menuHelp->Append(new wxMenuItem(menuHelp, MENU_ABOUT_ID, _T("About\tF1"), _T("About the application"), wxITEM_NORMAL));
    menuBar->Append(menuHelp, _T("&Help"));

    SetMenuBar(menuBar);

    // Statusbar
    /*
    statusBar = new wxStatusBar(this, STATUSBAR_ID, 0, _T("ID_STATUSBAR1"));
    int __wxStatusBarWidths_1[1] = { -1 };
    int __wxStatusBarStyles_1[1] = { wxSB_NORMAL };
    statusBar->SetFieldsCount(1, __wxStatusBarWidths_1);
    statusBar->SetStatusStyles(1, __wxStatusBarStyles_1);
    statusBar->SetDoubleBuffered(true);
    SetStatusBar(statusBar);
    */

    SetSizerAndFit(mainSizer);
    RestoreWindowPosition();
    RefreshDramTimings();
    RefreshChipsetTimings();
    wxLogStatus(_T("OK"));
}

Nforce2TWKRFrame::~Nforce2TWKRFrame() {
    isClosing = true;
    settings.Save();
    trayIcon->Destroy();

    // Destroy the tabs first: they use cpu and WinRing0, and destroying the notebook
    // can still send page change events
    DestroyChildren();

    delete cpu;
    cpu = NULL;
    DeinitOpenLibSys(&m_hOpenLibSys);
}

// ---------------------------------------------------------------------------
// Window position
// ---------------------------------------------------------------------------

void Nforce2TWKRFrame::RestoreWindowPosition() {
    if (settings.SaveWindowPosition && (settings.WindowTop != 0 || settings.WindowLeft != 0)) {
        wxPoint pos(settings.WindowLeft, settings.WindowTop);

        // Only restore if the title bar is on a connected display (e.g. a monitor was removed)
        if (wxDisplay::GetFromPoint(pos + wxPoint(20, 10)) != wxNOT_FOUND) {
            Move(pos);
            return;
        }
    }

    Center(wxCENTER_ON_SCREEN);
}

void Nforce2TWKRFrame::StoreWindowPosition() {
    // Position is meaningless while minimized or hidden in the tray
    if (!IsShown() || IsIconized()) {
        return;
    }

    wxPoint pos = GetPosition();

    // Windows moves minimized windows to -32000
    if (pos.x <= -32000 || pos.y <= -32000) {
        return;
    }

    settings.WindowLeft = pos.x;
    settings.WindowTop = pos.y;
}

void Nforce2TWKRFrame::OnMove(wxMoveEvent& event) {
    StoreWindowPosition();
    event.Skip();
}

void Nforce2TWKRFrame::OnClose(wxCloseEvent& event) {
    StoreWindowPosition();
    isClosing = true;
    event.Skip();
}

// ---------------------------------------------------------------------------
// Minimize to tray
// ---------------------------------------------------------------------------

void Nforce2TWKRFrame::OnIconize(wxIconizeEvent& event) {
    event.Skip();

    if (!event.IsIconized() || !settings.MinimizeToTray) {
        return;
    }

    trayIcon->SetIcon(appIcon16x16, _T("NForce2 TWKR"));
    Hide();

    if (!settings.MinimizeHintShown) {
        trayIcon->ShowBalloon(_T("NForce2 TWKR is minimized in the tray."),
                              _T("Double click the system tray icon to restore the application."),
                              5000, wxICON_INFORMATION);
    }
}

void Nforce2TWKRFrame::RestoreFromTray() {
    Show(true);
    Iconize(false);
    Raise();
    SetFocus();

    if (trayIcon->IsIconInstalled()) {
        trayIcon->RemoveIcon();
    }

    if (!settings.MinimizeHintShown) {
        settings.MinimizeHintShown = true;
        settings.Save();
    }
}

void Nforce2TWKRFrame::RefreshDramTimings() {
    Registers::ReadTimings(timingDefs, COUNT_OF(timingDefs));
    Registers::ReadDimmDrive(dimmDriveDefs, COUNT_OF(dimmDriveDefs));
    Registers::ReadRomsipValues(romsipDefs, COUNT_OF(romsipDefs));
}

void Nforce2TWKRFrame::RefreshChipsetTimings() {
    Registers::ReadTimings(chipsetTimingDefs, COUNT_OF(chipsetTimingDefs));
    Registers::ReadTimings(s2kTimings, COUNT_OF(s2kTimings));
}

void Nforce2TWKRFrame::OnQuit(wxCommandEvent& event) {
    Close();
}

void Nforce2TWKRFrame::OnOpenSettings(wxCommandEvent& event) {
    SettingsWindow settingsDialog(this, _("Options"), settings);
    settingsDialog.ShowModal();
    tweaksPanel->SetFidMethod(settings.MultiplierMethod);
}

void Nforce2TWKRFrame::OnAbout(wxCommandEvent& WXUNUSED(event)) {
    wxAboutDialogInfo aboutInfo;
    aboutInfo.SetIcon(appIcon48x48);
    aboutInfo.SetName("NForce2 TWKR");
    aboutInfo.SetVersion(Utils::GetAppVersion());
    aboutInfo.SetDescription(wxString::Format("Build %s, %s", Utils::GetBuildCount(), Utils::GetBuildDate()));
    aboutInfo.SetCopyright("(C) 2021-2024 Ivan Rusanov");
    aboutInfo.SetWebSite("https://github.com/irusanov/Nforce2TWKR-wx");

    wxAboutBox(aboutInfo, this);
}

void Nforce2TWKRFrame::OnRefreshButtonClick(wxCommandEvent& event) {
    if (isClosing) {
        return;
    }

    wxWindow* page = mainTabs->GetCurrentPage();

    if (page == dramPanel) {
        RefreshDramTimings();
    } else if (page == chipsetPanel) {
        RefreshChipsetTimings();
        chipsetPanel->RefreshData();
    } else if (page == tweaksPanel) {
        tweaksPanel->RefreshData();
    } else if (page == infoPanel) {
        infoPanel->RefreshData();
        chipsetPanel->SyncFsb();
    }
}

void Nforce2TWKRFrame::OnApplyButtonClick(wxCommandEvent& event) {
    if (isClosing) {
        return;
    }

    wxWindow* page = mainTabs->GetCurrentPage();

    if (page == dramPanel) {
        Registers::WriteTimings(timingDefs, COUNT_OF(timingDefs), false);
        Registers::WriteDimmDrive(dimmDriveDefs, COUNT_OF(dimmDriveDefs));
        Registers::WriteRomsipValues(romsipDefs, COUNT_OF(romsipDefs));
        Registers::WriteBurstMode(timingDefs, COUNT_OF(timingDefs));
        Registers::WriteDriveStrengthMode(timingDefs, COUNT_OF(timingDefs));
        RefreshDramTimings();
    }

    if (page == chipsetPanel) {
        Registers::WriteTimings(chipsetTimingDefs, COUNT_OF(chipsetTimingDefs), false);
        Registers::WriteTimings(s2kTimings, COUNT_OF(s2kTimings), false);
        Registers::WriteBusDisconnect();
        if (!chipsetPanel->ApplyPciClock()) {
            wxMessageBox(_("PCI clock could not be verified or changed. FSB was left unchanged."), _("PCI clock"), wxOK | wxICON_ERROR, this);
            chipsetPanel->RefreshData();
            return;
        }
        double targetFsb = chipsetPanel->GetTargetFsb();
        int targetPll = cpu->GetPll().GetPllFromFsb(targetFsb);
        if (targetFsb != 0 && targetPll != 0) {
            cpu->RefreshClockEstimate();
            if (cpu->GetPll().nforce2_set_fsb_pll(targetFsb, targetPll, cpu->GetCpuInfo().fsb) != 0)
                wxMessageBox(_("FSB change failed. Check the current clock before retrying."), _("FSB"), wxOK | wxICON_ERROR, this);
        }
        RefreshChipsetTimings();
        chipsetPanel->RefreshData();
    }

    if (page == tweaksPanel) {
        tweaksPanel->Apply();
    }
}

void Nforce2TWKRFrame::OnPageChanged(wxBookCtrlEvent& event) {
    if (isClosing) {
        return;
    }

    currentPageIndex = event.GetSelection();

    if (currentPageIndex < 0 || currentPageIndex >= static_cast<int>(mainTabs->GetPageCount())) {
        return;
    }

    wxWindow* page = mainTabs->GetPage(currentPageIndex);

    if (page == chipsetPanel && chipsetPanel->GetTargetFsb() == 0) {
        cpu->RefreshClockEstimate();
        chipsetPanel->SyncFsb();
    } else if (page == infoPanel) {
        infoPanel->RefreshData();
        chipsetPanel->SyncFsb();
    } else if (page == tweaksPanel) {
        tweaksPanel->RefreshData();
    }
}

void Nforce2TWKRFrame::OnProfileSaveMenuClick(wxCommandEvent& event) {
    ProfileSaveWindow profileDialog(this, profiles);
    profileDialog.ShowModal();
}

void Nforce2TWKRFrame::OnProfileLoadMenuClick(wxCommandEvent& event) {
    wxFileDialog openFileDialog(this, _("Load Profile"), profiles.GetDefaultPath(), wxEmptyString,
                                _("Profile (*.profile)|*.profile"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);

    if (openFileDialog.ShowModal() != wxID_OK || !wxFileExists(openFileDialog.GetPath())) {
        return;
    }

    ProfilePreloadWindow profileDialog(this, profiles, openFileDialog.GetPath());
    profileDialog.ShowModal();
}

void Nforce2TWKRFrame::OnBotMenuClick(wxCommandEvent& event) {
    ValidationBotDialog botDialog(this, "Auto Validation Bot", settings, cpu);

    // Keep the Chipset tab FSB display in sync while the bot runs (not in Ultra mode)
    ChipsetPanel* panel = chipsetPanel;
    botDialog.SetFsbChangedCallback([panel](double fsb) {
        panel->SetTargetFsb(fsb);
    });

    botDialog.ShowModal();

    // The bot may have changed the FSB, refresh the chipset tab
    RefreshChipsetTimings();
    chipsetPanel->RefreshData();
}
