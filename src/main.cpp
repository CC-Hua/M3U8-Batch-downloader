#include "common.h"
#include "ui.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = MainWindow::Inst().Create(hInstance);
    int rc = 0;
    if (ok) rc = MainWindow::Inst().Run();
    CoUninitialize();
    return rc;
}
