#include "FidChgDriver.h"
#include <cstdio>

FidChgDriver::FidChgDriver() : device(INVALID_HANDLE_VALUE), manager(NULL), service(NULL) {
}

FidChgDriver::~FidChgDriver() {
    Close();
}

bool FidChgDriver::FileExists(const std::string& path) {
    DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool FidChgDriver::IsOpen() const {
    return device != INVALID_HANDLE_VALUE;
}

const std::string& FidChgDriver::Error() const {
    return error;
}

bool FidChgDriver::Fail(const char* step, DWORD code) {
    char text[96];
    sprintf(text, "%s failed, Windows error %lu", step, code);
    error = text;
    return false;
}

bool FidChgDriver::OpenDevice() {
    device = CreateFileA("\\\\.\\FidChg", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, 0, NULL);
    return IsOpen();
}

void FidChgDriver::RemoveService(SC_HANDLE handle) {
    SERVICE_STATUS status;
    ControlService(handle, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 20 && QueryServiceStatus(handle, &status) && status.dwCurrentState != SERVICE_STOPPED; i++) {
        Sleep(50);
    }
    DeleteService(handle);
    CloseServiceHandle(handle);
}

bool FidChgDriver::StartDriver(const std::string& path) {
    manager = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!manager) {
        return Fail("OpenSCManager", GetLastError());
    }

    // Left over after a crash or reset
    const DWORD access = SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE;
    SC_HANDLE old = OpenServiceA(manager, FIDCHG_SERVICE_NAME, access);
    if (old) {
        RemoveService(old);
    }

    service = CreateServiceA(manager, FIDCHG_SERVICE_NAME, FIDCHG_SERVICE_NAME, access, SERVICE_KERNEL_DRIVER,
                             SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, path.c_str(), NULL, NULL, NULL, NULL, NULL);
    if (!service) {
        return Fail("CreateService", GetLastError());
    }
    if (!StartServiceA(service, 0, NULL)) {
        return Fail("StartService", GetLastError());
    }
    return true;
}

bool FidChgDriver::Open(const std::string& path) {
    Close();
    error.clear();

    // The driver may already be loaded by its own utility
    if (OpenDevice()) {
        return true;
    }
    if (!FileExists(path)) {
        error = "fidchg.sys not found";
        return false;
    }
    if (StartDriver(path) && !OpenDevice()) {
        Fail("Opening the fidchg.sys device", GetLastError());
    }
    if (!IsOpen()) {
        Close();
        return false;
    }
    return true;
}

void FidChgDriver::Close() {
    if (IsOpen()) {
        CloseHandle(device);
        device = INVALID_HANDLE_VALUE;
    }
    if (service) {
        RemoveService(service);
        service = NULL;
    }
    if (manager) {
        CloseServiceHandle(manager);
        manager = NULL;
    }
}

bool FidChgDriver::ReadStatus(FidChg::Status& status) {
    // Larger than needed: a driver that knows more fields than fit returns only the oldest ones
    union {
        FidChg::Status status;
        BYTE space[256];
    } reply;
    DWORD size = 0;
    memset(&reply, 0, sizeof(reply));
    bool ok = DeviceIoControl(device, FidChg::IOCTL_STATUS, NULL, 0, &reply, sizeof(reply), &size, NULL) != 0;
    status = reply.status;
    if (!ok) {
        return Fail("Reading the fidchg.sys status", GetLastError());
    }
    if (!FidChg::CompleteStatus(status, size)) {
        error = "fidchg.sys returned a status of another size";
        return false;
    }
    return true;
}

bool FidChgDriver::SetFid(int fid, DWORD sgtc, FidChg::SetReply& reply) {
    FidChg::SetRequest request = { FidChg::INTERFACE_VERSION, (DWORD)fid, sgtc };
    DWORD size = 0;
    memset(&reply, 0, sizeof(reply));
    if (!DeviceIoControl(device, FidChg::IOCTL_SET_FID, &request, sizeof(request), &reply, sizeof(reply), &size, NULL)) {
        return Fail("The fidchg.sys change request", GetLastError());
    }
    if (size != sizeof(reply)) {
        error = "fidchg.sys returned a reply of another size";
        return false;
    }
    return true;
}
