// main.cpp - entry point and the main window (a tab control hosting the five views).

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include "app.h"
#include "gui_common.h"
#include "gui_about.h"
#include "gui_scan.h"
#include "gui_drivers.h"
#include "gui_browse.h"
#include "storage.h"
#include "wmi_collect.h"
#include "driver_install_core.h"
#include "install_queue.h"
#include "software.h"
#include "resource.h"

namespace {

const wchar_t kMainClass[] = L"xSpec32_MainWindow";

enum { TAB_ABOUT = 0, TAB_SCAN = 1, TAB_SOFTWARE = 2, TAB_DRIVERS = 3, TAB_BROWSE = 4 };

HWND g_tab, g_aboutPanel, g_scanPanel, g_softwarePanel, g_driversPanel, g_browsePanel;
HMENU g_menu;   // menu bar; only attached to the window while Alt/F10 menu mode is active

// ---- Help > About xSpec32 ----------------------------------------------------------

INT_PTR CALLBACK AboutBoxProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM)
{
    static HFONT nameFont;
    static HICON icon;
    switch (msg) {
    case WM_INITDIALOG: {
        icon = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 48, 48, 0);
        if (icon) SendDlgItemMessageW(dlg, IDC_ABOUT_ICON, STM_SETICON, (WPARAM)icon, 0);

        // Name in a larger bold version of the dialog font.
        LOGFONTW lf;
        HFONT dlgFont = (HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0);
        if (dlgFont && GetObjectW(dlgFont, sizeof(lf), &lf)) {
            lf.lfHeight = lf.lfHeight * 3 / 2;
            lf.lfWeight = FW_BOLD;
            nameFont = CreateFontIndirectW(&lf);
            if (nameFont) SendDlgItemMessageW(dlg, IDC_ABOUT_NAME, WM_SETFONT, (WPARAM)nameFont, FALSE);
        }
        SetDlgItemTextW(dlg, IDC_ABOUT_NAME, APP_NAME);
        SetDlgItemTextW(dlg, IDC_ABOUT_VERSION, (std::wstring(L"Version ") + APP_VERSION).c_str());
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) EndDialog(dlg, 0);
        return TRUE;
    case WM_DESTROY:
        if (nameFont) DeleteObject(nameFont);
        if (icon) DestroyIcon(icon);
        nameFont = NULL;
        icon = NULL;
        return FALSE;
    }
    return FALSE;
}

void ShowTab(int index)
{
    if (index == TAB_SCAN) ScanPanel_RefreshCategories(g_scanPanel);
    else if (index == TAB_BROWSE) BrowsePanel_Refresh(g_browsePanel);
    ShowWindow(g_aboutPanel, index == TAB_ABOUT ? SW_SHOW : SW_HIDE);
    ShowWindow(g_scanPanel, index == TAB_SCAN ? SW_SHOW : SW_HIDE);
    ShowWindow(g_softwarePanel, index == TAB_SOFTWARE ? SW_SHOW : SW_HIDE);
    ShowWindow(g_driversPanel, index == TAB_DRIVERS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_browsePanel, index == TAB_BROWSE ? SW_SHOW : SW_HIDE);
    if (index == TAB_DRIVERS) DriversPanel_OnShow(g_driversPanel);   // after it's visible
    if (index == TAB_SOFTWARE) SoftwarePanel_OnShow();
}

void SelectTab(int index)
{
    TabCtrl_SetCurSel(g_tab, index);
    ShowTab(index);
}

void Layout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int m = 6;
    int w = rc.right - 2 * m, h = rc.bottom - 2 * m;
    MoveWindow(g_tab, m, m, w, h, TRUE);

    RECT page = { 0, 0, w, h };
    TabCtrl_AdjustRect(g_tab, FALSE, &page);
    OffsetRect(&page, m, m);
    MoveWindow(g_aboutPanel, page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
    MoveWindow(g_scanPanel, page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
    MoveWindow(g_softwarePanel, page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
    MoveWindow(g_driversPanel, page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
    MoveWindow(g_browsePanel, page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        g_tab = Gui_Create(WC_TABCONTROLW, L"", WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, 0, hwnd, 1);
        g_aboutPanel = AboutPanel_Create(hwnd);
        g_scanPanel = ScanPanel_Create(hwnd);
        g_softwarePanel = SoftwarePanel_Create(hwnd);
        g_driversPanel = DriversPanel_Create(hwnd);
        g_browsePanel = BrowsePanel_Create(hwnd);
        if (!g_tab || !g_aboutPanel || !g_scanPanel || !g_softwarePanel || !g_driversPanel || !g_browsePanel)
            return -1;

        TCITEMW ti;
        ZeroMemory(&ti, sizeof(ti));
        ti.mask = TCIF_TEXT;
        ti.pszText = (LPWSTR)L"About";
        TabCtrl_InsertItem(g_tab, TAB_ABOUT, &ti);
        ti.pszText = (LPWSTR)L"Scan This PC";
        TabCtrl_InsertItem(g_tab, TAB_SCAN, &ti);
        ti.pszText = (LPWSTR)L"Software";
        TabCtrl_InsertItem(g_tab, TAB_SOFTWARE, &ti);
        ti.pszText = (LPWSTR)L"Drivers";
        TabCtrl_InsertItem(g_tab, TAB_DRIVERS, &ti);
        ti.pszText = (LPWSTR)L"Saved Devices";
        TabCtrl_InsertItem(g_tab, TAB_BROWSE, &ti);

        // The panels sit on top of the tab control's page area.
        SetWindowPos(g_aboutPanel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_scanPanel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_softwarePanel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_driversPanel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_browsePanel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        Layout(hwnd);
        ShowTab(TAB_ABOUT);
        PostMessageW(g_scanPanel, WM_APP_START_SCAN, 0, 0);
        g_menu = LoadMenuW(g_hInst, MAKEINTRESOURCEW(IDR_MAINMENU));
        return 0;
    }

    // Hidden menu bar, like Explorer on Vista+: Alt or F10 (SC_KEYMENU) attaches it before
    // DefWindowProc enters menu mode; it's removed again once the menu loop ends.
    // Alt+Space (lParam ' ') is the system menu, so the bar stays hidden for that.
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam != L' ' && g_menu && !GetMenu(hwnd)) {
            SetMenu(hwnd, g_menu);
            DrawMenuBar(hwnd);
        }
        break;

    case WM_EXITMENULOOP:
        if (GetMenu(hwnd)) PostMessageW(hwnd, WM_APP_HIDE_MENU, 0, 0);
        break;

    case WM_APP_HIDE_MENU:
        if (GetMenu(hwnd)) SetMenu(hwnd, NULL);   // detaches without destroying g_menu
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDM_HELP_ABOUT) {
            DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_ABOUT), hwnd, AboutBoxProc, 0);
            return 0;
        }
        // Enter / Esc (from IsDialogMessage) belong to the Software tab while it shows.
        if ((LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) && IsWindowVisible(g_softwarePanel)) {
            SendMessageW(g_softwarePanel, WM_COMMAND, wParam, lParam);
            return 0;
        }
        break;

    case WM_CLOSE:
        if (!SoftwarePanel_CanClose(hwnd)) return 0;
        SoftwarePanel_Shutdown();
        DestroyWindow(hwnd);
        return 0;

    case WM_APP_EDIT_SOFTWARE: {   // Saved Devices > Edit Software...
        DeviceRef* ref = (DeviceRef*)lParam;
        SelectTab(TAB_SOFTWARE);
        SoftwarePanel_OpenDevice(ref->folder, ref->name);
        delete ref;
        return 0;
    }

    case WM_SIZE:
        if (g_tab) Layout(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = 800;
        mmi->ptMinTrackSize.y = 500;
        return 0;
    }

    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->hwndFrom == g_tab && nh->code == TCN_SELCHANGE) ShowTab(TabCtrl_GetCurSel(g_tab));
        break;
    }

    case WM_APP_START_SCAN:   // e.g. from the About tab after an Experience Index assessment
        PostMessageW(g_scanPanel, WM_APP_START_SCAN, 0, 0);
        return 0;

    case WM_APP_SCAN_RESULT:
        AboutPanel_SetScan(g_aboutPanel, *(const ScanResult*)lParam);
        SoftwarePanel_SetScan(*(const ScanResult*)lParam);
        BrowsePanel_SetScan(g_browsePanel, *(const ScanResult*)lParam);
        return 0;

    case WM_DESTROY:
        SetMenu(hwnd, NULL);
        if (g_menu) DestroyMenu(g_menu);
        g_menu = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool RegisterMainClass()
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = g_hInst;
    wc.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kMainClass;
    return RegisterClassExW(&wc) != 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nShow)
{
    // No "insert a disk" / "drive not ready" system dialogs when run from removable media.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    g_hInst = hInst;

    // Started (elevated) by the Drivers tab to do one install job: do it and exit, no window.
    int jobExitCode = 0;
    if (RunDriverJobFromCommandLine(&jobExitCode)) return jobExitCode;

    // OleInitialize (not just CoInitializeEx) so the folder picker can use the newer dialog.
    HRESULT hrCom = OleInitialize(NULL);
    // Process-wide COM security for WMI; failure (e.g. already set) is harmless.
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                         NULL, EOAC_NONE, NULL);

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);
    Gui_InitFonts();

    if (!RegisterMainClass() || !AboutPanel_Register() || !ScanPanel_Register() || !SoftwarePanel_Register() ||
        !DriversPanel_Register() || !BrowsePanel_Register()) {
        MessageBoxW(NULL, L"The program couldn't register its windows.", APP_NAME, MB_ICONERROR);
        return 1;
    }

    std::wstring folderErr;
    bool folderOk = EnsureDeviceList(&folderErr);
    if (folderOk) EnsureDriversFolder();

    HWND hwnd = CreateWindowExW(0, kMainClass, APP_NAME, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700, NULL, NULL, hInst, NULL);
    if (!hwnd) {
        MessageBoxW(NULL, L"The program couldn't create its main window.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    if (!folderOk) {
        std::wstring msg = L"The \"Device List\" folder couldn't be created next to the program.\n\n" + folderErr +
                           L"\n\nThe drive may be read-only or write-protected. You can still scan this PC "
                           L"and view saved devices, but saving won't work until the program is run from a "
                           L"writable location.";
        MessageBoxW(hwnd, msg.c_str(), APP_NAME, MB_ICONWARNING);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        HWND queue = InstallQueue_Window();   // its own top-level window: Tab etc. go to it
        if (queue && (msg.hwnd == queue || IsChild(queue, msg.hwnd))) {
            if (IsDialogMessageW(queue, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        HWND software = SoftwarePanel_Window();
        if (software && IsWindowVisible(software) && (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)) &&
            TranslateAcceleratorW(software, SoftwarePanel_Accel(), &msg))
            continue;
        HWND labelEdit = BrowsePanel_LabelEdit();
        if ((!labelEdit || msg.hwnd != labelEdit) && IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gui_FreeFonts();
    if (SUCCEEDED(hrCom)) OleUninitialize();
    return (int)msg.wParam;
}
