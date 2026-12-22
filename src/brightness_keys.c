#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <wbemcli.h>
#include <wchar.h>

#ifdef KEYS_DEBUG
#include <stdio.h>
#define DBG(...) printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

typedef struct _PHYSICAL_MONITOR {
    HANDLE hPhysicalMonitor;
    WCHAR szPhysicalMonitorDescription[128];
} PHYSICAL_MONITOR, *LPPHYSICAL_MONITOR;

typedef BOOL (WINAPI *PFN_GetNumber)(HMONITOR, LPDWORD);
typedef BOOL (WINAPI *PFN_GetMonitors)(HMONITOR, DWORD, LPPHYSICAL_MONITOR);
typedef BOOL (WINAPI *PFN_GetBrightness)(HANDLE, LPDWORD, LPDWORD, LPDWORD);
typedef BOOL (WINAPI *PFN_SetBrightness)(HANDLE, DWORD);
typedef BOOL (WINAPI *PFN_Destroy)(HANDLE);

static PFN_GetNumber pGetNumber;
static PFN_GetMonitors pGetMonitors;
static PFN_GetBrightness pGetBrightness;
static PFN_SetBrightness pSetBrightness;
static PFN_Destroy pDestroyMonitor;

static IWbemServices *g_wmi = NULL;

static int load_dxva2(void)
{
    HMODULE mod = LoadLibraryW(L"dxva2.dll");
    if (!mod) return 0;
    pGetNumber = (PFN_GetNumber)GetProcAddress(mod, "GetNumberOfPhysicalMonitorsFromHMONITOR");
    pGetMonitors = (PFN_GetMonitors)GetProcAddress(mod, "GetPhysicalMonitorsFromHMONITOR");
    pGetBrightness = (PFN_GetBrightness)GetProcAddress(mod, "GetMonitorBrightness");
    pSetBrightness = (PFN_SetBrightness)GetProcAddress(mod, "SetMonitorBrightness");
    pDestroyMonitor = (PFN_Destroy)GetProcAddress(mod, "DestroyPhysicalMonitor");
    return pGetNumber && pGetMonitors && pGetBrightness
        && pSetBrightness && pDestroyMonitor;
}

static int init_wmi(void)
{
    IWbemLocator *loc = NULL;
    BSTR ns;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DBG("CoInitializeEx hr=0x%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 0;
    hr = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWbemLocator, (void **)&loc);
    DBG("CoCreateInstance hr=0x%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !loc) return 0;
    ns = SysAllocString(L"ROOT\\WMI");
    hr = loc->lpVtbl->ConnectServer(loc, ns, NULL, NULL, NULL, 0, NULL, NULL, &g_wmi);
    DBG("ConnectServer hr=0x%08lx svc=%p\n", (unsigned long)hr, (void *)g_wmi);
    SysFreeString(ns);
    loc->lpVtbl->Release(loc);
    if (g_wmi) {
        HRESULT hr2 = CoSetProxyBlanket((IUnknown *)g_wmi, RPC_C_AUTHN_WINNT,
            RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL,
            RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
        DBG("CoSetProxyBlanket hr=0x%08lx\n", (unsigned long)hr2);
    }
    return SUCCEEDED(hr) && g_wmi != NULL;
}

static int variant_to_int(VARIANT *v)
{
    switch (v->vt) {
    case VT_UI1: return (int)v->bVal;
    case VT_I1: return (int)v->cVal;
    case VT_I2: return (int)v->iVal;
    case VT_UI2: return (int)v->uiVal;
    case VT_I4: return (int)v->lVal;
    case VT_UI4: return (int)v->ulVal;
    case VT_INT: return v->intVal;
    case VT_UINT: return (int)v->uintVal;
    default: return -1;
    }
}

static int read_internal(void)
{
    BSTR lang, query;
    IEnumWbemClassObject *en = NULL;
    int result = -1;

    if (!g_wmi) return -1;
    lang = SysAllocString(L"WQL");
    query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    if (lang && query && SUCCEEDED(g_wmi->lpVtbl->ExecQuery(g_wmi, lang, query,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &en)) && en) {
        IWbemClassObject *obj = NULL;
        ULONG returned = 0;
        if (en->lpVtbl->Next(en, 500, 1, &obj, &returned) == S_OK
                && returned > 0 && obj) {
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(obj->lpVtbl->Get(obj, L"CurrentBrightness", 0, &v, NULL, NULL))) {
                int val = variant_to_int(&v);
                if (val >= 0) result = val;
            }
            VariantClear(&v);
            obj->lpVtbl->Release(obj);
        }
        en->lpVtbl->Release(en);
    }
    if (lang) SysFreeString(lang);
    if (query) SysFreeString(query);
    return result;
}

static void set_external(int value)
{
    POINT pt;
    HMONITOR mon;
    DWORD count = 0, i;
    LPPHYSICAL_MONITOR list;

    if (!pGetNumber) return;
    GetCursorPos(&pt);
    mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (!pGetNumber(mon, &count) || count == 0) return;
    list = (LPPHYSICAL_MONITOR)HeapAlloc(GetProcessHeap(), 0,
        count * sizeof(PHYSICAL_MONITOR));
    if (!list) return;
    if (pGetMonitors(mon, count, list)) {
        for (i = 0; i < count; i++) {
            DWORD lo = 0, cur = 0, hi = 0;
            if (pGetBrightness(list[i].hPhysicalMonitor, &lo, &cur, &hi)) {
                DWORD v = (DWORD)value;
                if (v < lo) v = lo;
                if (v > hi) v = hi;
                DBG("set external %lu\n", (unsigned long)v);
                pSetBrightness(list[i].hPhysicalMonitor, v);
            }
            pDestroyMonitor(list[i].hPhysicalMonitor);
        }
    }
    HeapFree(GetProcessHeap(), 0, list);
}

int WINAPI WinMain(HINSTANCE hinst, HINSTANCE hprev, LPSTR cmdline, int show)
{
    IEnumWbemClassObject *en = NULL;
    BSTR lang, query;
    HRESULT hr;
    int initial;

    (void)hinst;
    (void)hprev;
    (void)cmdline;
    (void)show;

    if (!load_dxva2()) return 1;
    if (!init_wmi()) return 1;

    initial = read_internal();
    if (initial >= 0) set_external(initial);

    lang = SysAllocString(L"WQL");
    query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessEvent");
    hr = g_wmi->lpVtbl->ExecNotificationQuery(g_wmi, lang, query,
        WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY, NULL, &en);
    DBG("ExecNotificationQuery hr=0x%08lx en=%p\n", (unsigned long)hr, (void *)en);
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !en) return 1;

    for (;;) {
        IWbemClassObject *obj = NULL;
        ULONG returned = 0;
        hr = en->lpVtbl->Next(en, 1000, 1, &obj, &returned);
        if (hr == S_OK && returned > 0 && obj) {
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(obj->lpVtbl->Get(obj, L"Brightness", 0, &v, NULL, NULL))) {
                int value = variant_to_int(&v);
                DBG("event brightness=%d\n", value);
                if (value >= 0) set_external(value);
            }
            VariantClear(&v);
            obj->lpVtbl->Release(obj);
        } else if (hr != WBEM_S_TIMEDOUT) {
            Sleep(200);
        }
    }
    return 0;
}
