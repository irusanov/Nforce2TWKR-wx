#include "dialogs/SettingsWindow.h"

wxBEGIN_EVENT_TABLE(SettingsWindow, wxDialog)
    EVT_BUTTON(wxID_APPLY, SettingsWindow::OnApplySettings)
    EVT_BUTTON(wxID_RESET, SettingsWindow::OnResetSettings)
    EVT_BUTTON(wxID_CLOSE, SettingsWindow::OnClose)
    EVT_CHECKBOX(wxID_ANY, SettingsWindow::OnMinimizeToTrayClick)
    EVT_CHECKBOX(wxID_ANY, SettingsWindow::OnSaveWindowPositionClick)
    EVT_CHOICE(wxID_ANY, SettingsWindow::OnMultiplierMethodChange)
wxEND_EVENT_TABLE()

SettingsWindow::SettingsWindow(wxWindow* parent, const wxString& title, AppSettings& appSettings)
    : wxDialog(parent, wxID_ANY, title, wxDefaultPosition),
      settings(&appSettings) {

    wxFont font = this->GetFont();
    font.SetFaceName(_T("Tahoma"));
    font.SetPointSize(8);
    this->SetFont(font);

    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    // Checkboxes
    checkBoxMinimizeToTray = new wxCheckBox(this, wxID_ANY, "Minimize to Tray");
    checkBoxSaveWindowPosition = new wxCheckBox(this, wxID_ANY, "Save Window Position");

    mainSizer->Add(checkBoxMinimizeToTray, 0, wxALL, 10);
    mainSizer->Add(checkBoxSaveWindowPosition, 0, wxALL & ~wxTOP, 10);

    // Same order as FidMethod
    wxBoxSizer* methodSizer = new wxBoxSizer(wxHORIZONTAL);
    choiceMultiplierMethod = new wxChoice(this, wxID_ANY);
    choiceMultiplierMethod->Append("Auto");
    choiceMultiplierMethod->Append("BIOS SMI (modded BIOS)");
    choiceMultiplierMethod->Append("fidchg.sys driver");
    choiceMultiplierMethod->Append("Direct MSR (unsafe on nForce2)");
    choiceMultiplierMethod->SetToolTip("Auto uses the BIOS SMI handler if the BIOS has it, otherwise fidchg.sys.\n"
                                       "fidchg.sys works with any BIOS. It needs a mobile K7 and 32-bit Windows XP.\n"
                                       "Get it from github.com/StaAVK/nf2-fidchg (Releases) and copy it next to the exe.\n"
                                       "Direct MSR can lock up the system.");
    methodSizer->Add(new wxStaticText(this, wxID_ANY, "Multiplier change method"), 0, wxALIGN_CENTER_VERTICAL);
    methodSizer->Add(choiceMultiplierMethod, 1, wxLEFT, 10);
    mainSizer->Add(methodSizer, 0, wxEXPAND | (wxALL & ~wxTOP), 10);

    // Buttons
    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);
    buttonResetSettings = new wxButton(this, wxID_RESET, "Reset");
    buttonClose = new wxButton(this, wxID_CLOSE, "Close");
    buttonApplySettings = new wxButton(this, wxID_APPLY, "Apply");

    buttonSizer->Add(buttonResetSettings, 0);
    buttonSizer->Add(buttonClose, 0, wxLEFT, 50);
    buttonSizer->Add(buttonApplySettings, 0, wxLEFT, 5);

    mainSizer->Add(buttonSizer, 0, wxALIGN_RIGHT | wxALL, 10);

    SetSizerAndFit(mainSizer);
    CenterOnParent();

    LoadOptions();
}

void SettingsWindow::LoadOptions() {
    checkBoxMinimizeToTray->SetValue(settings->MinimizeToTray);
    checkBoxSaveWindowPosition->SetValue(settings->SaveWindowPosition);
    choiceMultiplierMethod->SetSelection(settings->MultiplierMethod);
    buttonApplySettings->Enable(false);
}

void SettingsWindow::OnApplySettings(wxCommandEvent& event) {
    settings->MinimizeToTray = checkBoxMinimizeToTray->GetValue();
    settings->SaveWindowPosition = checkBoxSaveWindowPosition->GetValue();
    settings->MultiplierMethod = choiceMultiplierMethod->GetSelection();
    settings->Save();
    LoadOptions();
}

void SettingsWindow::OnResetSettings(wxCommandEvent& event) {
    wxString msg = "Do you want to reset application settings?";

    if (wxMessageBox(msg, "Confirmation", wxOK | wxCANCEL | wxICON_QUESTION) == wxOK) {
        settings->Reset();
        LoadOptions();
    }
}

void SettingsWindow::OnClose(wxCommandEvent& event) {
    Close();
}

void SettingsWindow::OnMinimizeToTrayClick(wxCommandEvent& event) {
    buttonApplySettings->Enable(true);
}

void SettingsWindow::OnSaveWindowPositionClick(wxCommandEvent& event) {
    buttonApplySettings->Enable(true);
}

void SettingsWindow::OnMultiplierMethodChange(wxCommandEvent& event) {
    buttonApplySettings->Enable(true);
}
