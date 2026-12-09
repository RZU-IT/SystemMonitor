#define COBJMACROS
#include <windows.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

/* Copyright RZU Informatique */

#define ID_REFRESH 101
#define ID_OUTPUT 102

static HWND output;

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
    wchar_t text[4096] = L"RZU SYSTEM MONITOR\r\n\r\n";
    wchar_t processor[256];
    wchar_t graphics[1024];
    MEMORYSTATUSEX memory;
    double thermal = 0;
    unsigned int gpu_thermal = 0;

    cpu_name(processor, 256);
    gpu_names(graphics, 1024);
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);

    append(text, 4096, L"PROCESSEUR\r\nNom                 : %ls\r\n", processor);
    if (acpi_temperature(&thermal)) append(text, 4096, L"Sonde thermique ACPI: %.1f °C\r\n", thermal);
    else append(text, 4096, L"Température         : non exposée par Windows\r\n");

    append(text, 4096, L"\r\nCARTE GRAPHIQUE\r\nNom                 : %ls\r\n", graphics);
    if (nvidia_temperature(&gpu_thermal)) append(text, 4096, L"Température NVIDIA  : %u °C\r\n", gpu_thermal);
    else append(text, 4096, L"Température         : sonde fabricant non disponible\r\n");

    double total = (double)memory.ullTotalPhys / 1073741824.0;
    double available = (double)memory.ullAvailPhys / 1073741824.0;
    append(text, 4096, L"\r\nMÉMOIRE RAM\r\nCapacité            : %.1f Go\r\nUtilisation         : %lu %%\r\nDisponible          : %.1f Go\r\nTempérature         : non exposée par Windows\r\n", total, memory.dwMemoryLoad, available);
    append(text, 4096, L"\r\nActualisation automatique toutes les 3 secondes.");
    SetWindowTextW(output, text);
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_CREATE: {
            HFONT font = CreateFontW(19, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
            output = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL, 20, 20, 740, 390, window, (HMENU)ID_OUTPUT, NULL, NULL);
            SendMessageW(output, WM_SETFONT, (WPARAM)font, TRUE);
            HWND button = CreateWindowW(L"BUTTON", L"Actualiser", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 620, 425, 140, 38, window, (HMENU)ID_REFRESH, NULL, NULL);
            SendMessageW(button, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
            SetTimer(window, 1, 3000, NULL);
            refresh_data();
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == ID_REFRESH) refresh_data();
            return 0;
        case WM_TIMER:
            refresh_data();
            return 0;
        case WM_DESTROY:
            KillTimer(window, 1);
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
    cls.hbrBackground = CreateSolidBrush(RGB(17, 19, 29));
    cls.lpszClassName = L"RZUSystemMonitorWindow";
    if (!RegisterClassExW(&cls)) return 1;

    HWND window = CreateWindowExW(0, cls.lpszClassName, L"RZU System Monitor", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 800, 520, NULL, NULL, instance, NULL);
    if (!window) return 1;
    ShowWindow(window, show);
    UpdateWindow(window);

    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return (int)message.wParam;
}
