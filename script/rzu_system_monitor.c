#define COBJMACROS
#include <windows.h>
#include <dwmapi.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

/* Copyright RZU Informatique */

#define ID_REFRESH 101
#define ID_OUTPUT 102

#define COLOR_BG RGB(17, 26, 28)
#define COLOR_PANEL RGB(25, 39, 42)
#define COLOR_BORDER RGB(48, 71, 74)
#define COLOR_TEXT RGB(235, 246, 242)
#define COLOR_MUTED RGB(151, 180, 175)
#define COLOR_ACCENT RGB(139, 216, 179)

static HWND output, refresh_button;
static HFONT heading_font, body_font, metric_font, small_font;
static HBRUSH panel_brush;
static wchar_t processor_name[256], graphics_name[1024];
static double total_memory, available_memory, acpi_thermal;
static DWORD memory_load;
static unsigned int graphics_thermal;
static BOOL has_acpi_thermal, has_graphics_thermal;

static void append(wchar_t *buffer, size_t capacity, const wchar_t *format, ...) {
    size_t used = wcslen(buffer);
    if (used >= capacity - 1) return;
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(buffer + used, capacity - used, _TRUNCATE, format, args);
    va_end(args);
}

static void cpu_name(wchar_t *value, DWORD capacity) {
    HKEY key;
    DWORD bytes = capacity * sizeof(wchar_t);
    value[0] = L'\0';
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"ProcessorNameString", NULL, NULL, (BYTE *)value, &bytes);
        RegCloseKey(key);
    }
    if (!value[0]) wcscpy_s(value, capacity, L"Processeur non identifié");
}

static void gpu_names(wchar_t *value, size_t capacity) {
    DISPLAY_DEVICEW device;
    DWORD index = 0;
    value[0] = L'\0';
    ZeroMemory(&device, sizeof(device));
    device.cb = sizeof(device);
    while (EnumDisplayDevicesW(NULL, index++, &device, 0)) {
        if ((device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) == 0 && device.DeviceString[0]) {
            if (value[0] && wcsstr(value, device.DeviceString) == NULL) append(value, capacity, L"\r\n                     ");
            if (wcsstr(value, device.DeviceString) == NULL) append(value, capacity, L"%ls", device.DeviceString);
        }
        ZeroMemory(&device, sizeof(device));
        device.cb = sizeof(device);
    }
    if (!value[0]) wcscpy_s(value, capacity, L"Carte graphique non identifiée");
}

static BOOL acpi_temperature(double *temperature) {
    HRESULT result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    BOOL initialized = SUCCEEDED(result);
    IWbemLocator *locator = NULL;
    IWbemServices *services = NULL;
    IEnumWbemClassObject *enumerator = NULL;
    IWbemClassObject *object = NULL;
    ULONG returned = 0;
    BOOL found = FALSE;

    if (FAILED(result) && result != RPC_E_CHANGED_MODE) return FALSE;
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
    result = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator);
    if (FAILED(result)) goto cleanup;

    BSTR scope = SysAllocString(L"ROOT\\WMI");
    result = IWbemLocator_ConnectServer(locator, scope, NULL, NULL, NULL, 0, NULL, NULL, &services);
    SysFreeString(scope);
    if (FAILED(result)) goto cleanup;

    result = CoSetProxyBlanket((IUnknown *)services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
    if (FAILED(result)) goto cleanup;

    BSTR language = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT CurrentTemperature FROM MSAcpi_ThermalZoneTemperature");
    result = IWbemServices_ExecQuery(services, language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &enumerator);
    SysFreeString(language);
    SysFreeString(query);
    if (FAILED(result)) goto cleanup;

    result = IEnumWbemClassObject_Next(enumerator, 2500, 1, &object, &returned);
    if (SUCCEEDED(result) && returned == 1) {
        VARIANT reading;
        VariantInit(&reading);
        if (SUCCEEDED(IWbemClassObject_Get(object, L"CurrentTemperature", 0, &reading, NULL, NULL))) {
            double raw = 0;
            if (reading.vt == VT_I4) raw = reading.lVal;
            else if (reading.vt == VT_UI4) raw = reading.ulVal;
            else if (reading.vt == VT_I2) raw = reading.iVal;
            if (raw > 0) {
                *temperature = raw / 10.0 - 273.15;
                found = TRUE;
            }
        }
        VariantClear(&reading);
    }

cleanup:
    if (object) IWbemClassObject_Release(object);
    if (enumerator) IEnumWbemClassObject_Release(enumerator);
    if (services) IWbemServices_Release(services);
    if (locator) IWbemLocator_Release(locator);
    if (initialized) CoUninitialize();
    return found;
}

static BOOL nvidia_temperature(unsigned int *temperature) {
    HMODULE library = LoadLibraryW(L"nvml.dll");
    if (!library) library = LoadLibraryW(L"nvml64.dll");
    if (!library) return FALSE;

    typedef int (__cdecl *nvml_init_fn)(void);
    typedef int (__cdecl *nvml_shutdown_fn)(void);
    typedef int (__cdecl *nvml_count_fn)(unsigned int *);
    typedef int (__cdecl *nvml_handle_fn)(unsigned int, void **);
    typedef int (__cdecl *nvml_temp_fn)(void *, unsigned int, unsigned int *);

    nvml_init_fn initialize = (nvml_init_fn)GetProcAddress(library, "nvmlInit_v2");
    nvml_shutdown_fn shutdown = (nvml_shutdown_fn)GetProcAddress(library, "nvmlShutdown");
    nvml_count_fn count_devices = (nvml_count_fn)GetProcAddress(library, "nvmlDeviceGetCount_v2");
    nvml_handle_fn get_device = (nvml_handle_fn)GetProcAddress(library, "nvmlDeviceGetHandleByIndex_v2");
    nvml_temp_fn get_temperature = (nvml_temp_fn)GetProcAddress(library, "nvmlDeviceGetTemperature");
    BOOL found = FALSE;

    if (initialize && shutdown && count_devices && get_device && get_temperature && initialize() == 0) {
        unsigned int count = 0;
        if (count_devices(&count) == 0 && count > 0) {
            void *device = NULL;
            if (get_device(0, &device) == 0 && get_temperature(device, 0, temperature) == 0) found = TRUE;
        }
        shutdown();
    }

    FreeLibrary(library);
    return found;
}

static void refresh_data(void) {
    wchar_t text[4096] = L"COREVIEW\r\n\r\n";
    wchar_t processor[256];
    wchar_t graphics[1024];
    MEMORYSTATUSEX memory;
    double thermal = 0;
    unsigned int gpu_thermal = 0;

    cpu_name(processor, 256);
    wcscpy_s(processor_name, 256, processor);
    gpu_names(graphics, 1024);
    wcscpy_s(graphics_name, 1024, graphics);
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);

    append(text, 4096, L"PROCESSEUR\r\nNom                 : %ls\r\n", processor);
    has_acpi_thermal = acpi_temperature(&thermal);
    acpi_thermal = thermal;
    if (has_acpi_thermal) append(text, 4096, L"Sonde thermique ACPI: %.1f °C\r\n", thermal);
    else append(text, 4096, L"Température         : non exposée par Windows\r\n");

    append(text, 4096, L"\r\nCARTE GRAPHIQUE\r\nNom                 : %ls\r\n", graphics);
    has_graphics_thermal = nvidia_temperature(&gpu_thermal);
    graphics_thermal = gpu_thermal;
    if (has_graphics_thermal) append(text, 4096, L"Température NVIDIA  : %u °C\r\n", gpu_thermal);
    else append(text, 4096, L"Température         : sonde fabricant non disponible\r\n");

    double total = (double)memory.ullTotalPhys / 1073741824.0;
    double available = (double)memory.ullAvailPhys / 1073741824.0;
    append(text, 4096, L"\r\nMÉMOIRE RAM\r\nCapacité            : %.1f Go\r\nUtilisation         : %lu %%\r\nDisponible          : %.1f Go\r\nTempérature         : non exposée par Windows\r\n", total, memory.dwMemoryLoad, available);
    total_memory = total;
    available_memory = available;
    memory_load = memory.dwMemoryLoad;
    SetWindowTextW(output, text);
    InvalidateRect(GetParent(output), NULL, FALSE);
}

static void text_at(HDC dc, RECT rect, const wchar_t *text, HFONT font, COLORREF color, UINT flags) {
    HGDIOBJ previous = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rect, flags | DT_NOPREFIX);
    SelectObject(dc, previous);
}

static void fill(HDC dc, RECT rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

static void card(HDC dc, RECT area, const wchar_t *title, const wchar_t *value, const wchar_t *detail) {
    fill(dc, area, COLOR_PANEL);
    fill(dc, (RECT){area.left, area.top, area.right, area.top + 3}, COLOR_ACCENT);
    text_at(dc, (RECT){area.left + 18, area.top + 18, area.right - 18, area.top + 42}, title, small_font, COLOR_MUTED, DT_LEFT);
    text_at(dc, (RECT){area.left + 18, area.top + 48, area.right - 18, area.top + 93}, value, metric_font, COLOR_TEXT, DT_LEFT);
    text_at(dc, (RECT){area.left + 18, area.top + 108, area.right - 18, area.bottom - 12}, detail, body_font, COLOR_MUTED, DT_LEFT | DT_WORDBREAK);
}

static void paint(HWND window) {
    PAINTSTRUCT context;
    HDC dc = BeginPaint(window, &context);
    RECT bounds;
    GetClientRect(window, &bounds);
    fill(dc, bounds, COLOR_BG);
    text_at(dc, (RECT){28, 22, bounds.right - 220, 65}, L"CoreView", heading_font, COLOR_TEXT, DT_LEFT);
    int gap = 14;
    int width = (bounds.right - 56 - gap * 2) / 3;
    wchar_t cpu_value[64], gpu_value[64], ram_value[64], ram_detail[128];
    if (has_acpi_thermal) swprintf_s(cpu_value, 64, L"%.1f °C ACPI", acpi_thermal);
    else wcscpy_s(cpu_value, 64, L"Détecté");
    if (has_graphics_thermal) swprintf_s(gpu_value, 64, L"%u °C", graphics_thermal);
    else wcscpy_s(gpu_value, 64, L"Détectée");
    swprintf_s(ram_value, 64, L"%lu %%", memory_load);
    swprintf_s(ram_detail, 128, L"%.1f Go utilisés sur %.1f Go\n%.1f Go disponibles", total_memory - available_memory, total_memory, available_memory);
    card(dc, (RECT){28, 122, 28 + width, 310}, L"PROCESSEUR", cpu_value, processor_name);
    card(dc, (RECT){28 + width + gap, 122, 28 + width * 2 + gap, 310}, L"CARTE GRAPHIQUE", gpu_value, graphics_name);
    card(dc, (RECT){28 + (width + gap) * 2, 122, bounds.right - 28, 310}, L"MÉMOIRE", ram_value, ram_detail);
    text_at(dc, (RECT){30, 332, bounds.right - 28, 356}, L"RELEVÉ SYSTÈME", small_font, COLOR_MUTED, DT_LEFT);
    text_at(dc, (RECT){28, bounds.bottom - 35, bounds.right - 28, bounds.bottom - 12},
            L"CoreView 0.2.0-dev · RZU Informatique", small_font, COLOR_MUTED, DT_LEFT);
    EndPaint(window, &context);
}

static void arrange(HWND window) {
    RECT bounds;
    GetClientRect(window, &bounds);
    MoveWindow(refresh_button, bounds.right - 166, 27, 138, 36, TRUE);
    MoveWindow(output, 28, 365, bounds.right - 56, bounds.bottom - 420, TRUE);
    InvalidateRect(window, NULL, FALSE);
}

static HFONT font(int size, int weight) {
    return CreateFontW(size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_CREATE: {
            heading_font = font(32, FW_SEMIBOLD);
            body_font = font(17, FW_NORMAL);
            metric_font = font(34, FW_SEMIBOLD);
            small_font = font(14, FW_NORMAL);
            panel_brush = CreateSolidBrush(COLOR_PANEL);
            output = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
                                     28, 365, 900, 200, window, (HMENU)ID_OUTPUT, NULL, NULL);
            SendMessageW(output, WM_SETFONT, (WPARAM)body_font, TRUE);
            SendMessageW(output, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(14, 14));
            refresh_button = CreateWindowW(L"BUTTON", L"Actualiser", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                            0, 0, 0, 0, window, (HMENU)ID_REFRESH, NULL, NULL);
            SetTimer(window, 1, 3000, NULL);
            arrange(window);
            refresh_data();
            return 0;
        }
        case WM_SIZE:
            arrange(window);
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lparam)->ptMinTrackSize = (POINT){900, 640};
            return 0;
        case WM_PAINT:
            paint(window);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wparam, COLOR_TEXT);
            SetBkColor((HDC)wparam, COLOR_PANEL);
            return (LRESULT)panel_brush;
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT *item = (DRAWITEMSTRUCT *)lparam;
            fill(item->hDC, item->rcItem, COLOR_ACCENT);
            RECT label = item->rcItem;
            label.top += 6;
            text_at(item->hDC, label, L"Actualiser", body_font,
                    COLOR_BG, DT_CENTER | DT_SINGLELINE);
            if (item->itemState & ODS_FOCUS) DrawFocusRect(item->hDC, &item->rcItem);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == ID_REFRESH) refresh_data();
            return 0;
        case WM_TIMER:
            refresh_data();
            return 0;
        case WM_DESTROY:
            KillTimer(window, 1);
            DeleteObject(heading_font);
            DeleteObject(body_font);
            DeleteObject(metric_font);
            DeleteObject(small_font);
            DeleteObject(panel_brush);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show) {
    (void)previous;
    (void)command;
    WNDCLASSEXW cls;
    ZeroMemory(&cls, sizeof(cls));
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    cls.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(1));
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.lpszClassName = L"RZUSystemMonitorWindow";
    if (!RegisterClassExW(&cls)) return 1;
    RECT work_area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
    int x = work_area.left + (work_area.right - work_area.left - 1000) / 2;
    int y = work_area.top + (work_area.bottom - work_area.top - 720) / 2;
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"CoreView", WS_OVERLAPPEDWINDOW,
                                  x, y, 1000, 720, NULL, NULL, instance, NULL);
    if (!window) return 1;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, 20, &dark, sizeof(dark));
    ShowWindow(window, show);
    UpdateWindow(window);
    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return (int)message.wParam;
}
