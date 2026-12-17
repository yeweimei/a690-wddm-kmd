/*
 * a690umd.c - minimal WDDM user-mode display driver (D3D10/11 UMD) skeleton
 *             for the a690 WDDM KMD.
 *
 * PURPOSE
 *   Give DXGI / d3d11 / DWM a *valid* UMD for the A690 adapter instead of
 *   them falling back to the vendor qcdx UMD (which crashes against our KMD).
 *   Every entry point here is a stub: the goal is to walk the normal
 *   handshake (OpenAdapter10_2 -> GetSupportedVersions -> GetCaps ->
 *   CalcPrivateDeviceSize -> CreateDevice) and log how far DWM gets.
 *
 * NOTES
 *   - Real functionality (resources, shaders, present...) will come from
 *     Mesa's d3d10umd + zink + turnip later; this file only proves the
 *     load path and logs the handshake.
 *   - Log goes to C:\Windows\Temp\a690umd.log (append, one line per call).
 */

#include <windows.h>
#include <d3d10umddi.h>

#define A690_UMD_LOG "C:\\Windows\\Temp\\a690umd.log"

static void A690Log(const char *s)
{
    HANDLE h;
    DWORD w;
    h = CreateFileA(A690_UMD_LOG, FILE_APPEND_DATA,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        SetFilePointer(h, 0, NULL, FILE_END);
        WriteFile(h, s, (DWORD)lstrlenA(s), &w, NULL);
        WriteFile(h, "\r\n", 2, &w, NULL);
        CloseHandle(h);
    }
    OutputDebugStringA(s);
}

/* ------------------------------------------------------------------ */
/* driver-private objects                                              */
/* ------------------------------------------------------------------ */

typedef struct _A690_ADAPTER {
    D3D10DDI_HRTADAPTER hRTAdapter;
    UINT Interface;
    UINT Version;
    UINT32 Magic;
} A690_ADAPTER;

typedef struct _A690_DEVICE {
    UINT32 Magic;
    D3D10DDI_HADAPTER hAdapter;
    D3D10DDI_HRTDEVICE hRTDevice;
    const void *pKTCallbacks;
    const void *pUMCallbacks;
    UINT Interface;
    UINT Version;
} A690_DEVICE;

#define A690_ADAPTER_MAGIC 0x41443630u /* "AD60" */
#define A690_DEVICE_MAGIC  0x41443644u /* "AD6D" */

/* ------------------------------------------------------------------ */
/* default stub: returns 0 (S_OK / no-op) for every device DDI         */
/* ------------------------------------------------------------------ */

static UINT_PTR APIENTRY A690Stub(void)
{
    return 0;
}

static void A690Zero(void *p, SIZE_T n)
{
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (n--)
        *b++ = 0;
}

static void A690StubFill(void *table, SIZE_T bytes)
{
    SIZE_T i;
    if (!table)
        return;
    for (i = 0; i + sizeof(void *) <= bytes; i += sizeof(void *)) {
        *(void **)((BYTE *)table + i) = (void *)(UINT_PTR)&A690Stub;
    }
}

/* ------------------------------------------------------------------ */
/* adapter functions                                                   */
/* ------------------------------------------------------------------ */

static void APIENTRY A690DestroyDevice(D3D10DDI_HDEVICE hDevice)
{
    A690_DEVICE *dev = (A690_DEVICE *)hDevice.pDrvPrivate;
    A690Log("pfnDestroyDevice");
    if (dev)
        dev->Magic = 0;
}

static SIZE_T APIENTRY A690CalcPrivateDeviceSize(D3D10DDI_HADAPTER hAdapter,
                                                 const D3D10DDIARG_CALCPRIVATEDEVICESIZE *p)
{
    A690Log("CalcPrivateDeviceSize");
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return sizeof(A690_DEVICE);
}

static HRESULT APIENTRY A690CreateDevice(D3D10DDI_HADAPTER hAdapter,
                                         D3D10DDIARG_CREATEDEVICE *p)
{
    A690_DEVICE *dev;

    if (!p || !p->hDrvDevice.pDrvPrivate)
        return E_INVALIDARG;

    dev = (A690_DEVICE *)p->hDrvDevice.pDrvPrivate;
    A690Zero(dev, sizeof(*dev));
    dev->Magic = A690_DEVICE_MAGIC;
    dev->hAdapter = hAdapter;
    dev->hRTDevice = p->hRTDevice;
    dev->pKTCallbacks = (const void *)p->pKTCallbacks;
    dev->pUMCallbacks = (const void *)p->pUMCallbacks;
    dev->Interface = p->Interface;
    dev->Version = p->Version;

    switch (p->Interface) {
    case D3D10_0_DDI_INTERFACE_VERSION:
        A690StubFill(p->pDeviceFuncs, sizeof(D3D10DDI_DEVICEFUNCS));
        p->pDeviceFuncs->pfnDestroyDevice = A690DestroyDevice;
        break;
    case D3D10_1_DDI_INTERFACE_VERSION:
        A690StubFill(p->p10_1DeviceFuncs, sizeof(D3D10_1DDI_DEVICEFUNCS));
        p->p10_1DeviceFuncs->pfnDestroyDevice = A690DestroyDevice;
        break;
    case D3D11_0_DDI_INTERFACE_VERSION:
        A690StubFill(p->p11DeviceFuncs, sizeof(D3D11DDI_DEVICEFUNCS));
        p->p11DeviceFuncs->pfnDestroyDevice = A690DestroyDevice;
        break;
    case D3D11_1_DDI_INTERFACE_VERSION:
        A690StubFill(p->p11_1DeviceFuncs, sizeof(D3D11_1DDI_DEVICEFUNCS));
        p->p11_1DeviceFuncs->pfnDestroyDevice = A690DestroyDevice;
        break;
    default:
        A690Log("CreateDevice: unsupported interface version, filling as D3D11_1");
        if (p->p11_1DeviceFuncs) {
            A690StubFill(p->p11_1DeviceFuncs, sizeof(D3D11_1DDI_DEVICEFUNCS));
            p->p11_1DeviceFuncs->pfnDestroyDevice = A690DestroyDevice;
        }
        break;
    }

    if (p->DXGIBaseDDI.pDXGIDDIBaseFunctions)
        A690StubFill(p->DXGIBaseDDI.pDXGIDDIBaseFunctions, sizeof(DXGI_DDI_BASE_FUNCTIONS));

    A690Log("CreateDevice OK");
    return S_OK;
}

static HRESULT APIENTRY A690CloseAdapter(D3D10DDI_HADAPTER hAdapter)
{
    A690_ADAPTER *ad = (A690_ADAPTER *)hAdapter.pDrvPrivate;
    A690Log("CloseAdapter");
    if (ad)
        ad->Magic = 0;
    return S_OK;
}

static const UINT64 A690SupportedVersions[] = {
    D3D10_0_DDI_SUPPORTED,
    D3D10_0_x_DDI_SUPPORTED,
    D3D10_0_7_DDI_SUPPORTED,
    D3D10_1_DDI_SUPPORTED,
    D3D10_1_x_DDI_SUPPORTED,
    D3D10_1_7_DDI_SUPPORTED,
    D3D11_0_DDI_SUPPORTED,
    D3D11_0_7_DDI_SUPPORTED,
    D3D11_1_DDI_SUPPORTED,
};

static HRESULT APIENTRY A690GetSupportedVersions(D3D10DDI_HADAPTER hAdapter,
                                                 UINT32 *puEntries,
                                                 UINT64 *pSupportedVersions)
{
    UINT32 n = (UINT32)(sizeof(A690SupportedVersions) / sizeof(A690SupportedVersions[0]));
    UNREFERENCED_PARAMETER(hAdapter);

    A690Log("GetSupportedVersions");
    if (!puEntries)
        return E_INVALIDARG;

    if (pSupportedVersions && *puEntries < n)
        return E_OUTOFMEMORY;

    *puEntries = n;
    if (pSupportedVersions) {
        UINT32 i;
        for (i = 0; i < n; i++)
            pSupportedVersions[i] = A690SupportedVersions[i];
    }
    return S_OK;
}

static HRESULT APIENTRY A690GetCaps(D3D10DDI_HADAPTER hAdapter,
                                   const D3D10_2DDIARG_GETCAPS *pData)
{
    UNREFERENCED_PARAMETER(hAdapter);
    if (!pData || !pData->pData)
        return E_INVALIDARG;

    A690Zero(pData->pData, pData->DataSize);

    switch (pData->Type) {
    case D3D11DDICAPS_3DPIPELINESUPPORT:
        if (pData->DataSize >= sizeof(D3D11DDI_3DPIPELINESUPPORT_CAPS)) {
            ((D3D11DDI_3DPIPELINESUPPORT_CAPS *)pData->pData)->Caps =
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0) |
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_1) |
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_11_0) |
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_11_1);
        }
        break;
    case D3D11DDICAPS_SHADER:
        if (pData->DataSize >= sizeof(D3D11DDI_SHADER_CAPS))
            ((D3D11DDI_SHADER_CAPS *)pData->pData)->Caps =
                D3D11DDICAPS_SHADER_COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X;
        break;
    case D3D11DDICAPS_THREADING:
        if (pData->DataSize >= sizeof(D3D11DDI_THREADING_CAPS))
            ((D3D11DDI_THREADING_CAPS *)pData->pData)->Caps = 0;
        break;
    case D3D11_1DDICAPS_D3D11_OPTIONS:
        if (pData->DataSize >= sizeof(D3D11_1DDI_D3D11_OPTIONS_DATA))
            ((D3D11_1DDI_D3D11_OPTIONS_DATA *)pData->pData)->OutputMergerLogicOp = TRUE;
        break;
    default:
        break;
    }
    A690Log("GetCaps");
    return S_OK;
}

/* ------------------------------------------------------------------ */
/* entry points                                                        */
/* ------------------------------------------------------------------ */

static HRESULT A690OpenAdapterCommon(D3D10DDIARG_OPENADAPTER *pOpenData)
{
    A690_ADAPTER *ad;

    if (!pOpenData)
        return E_INVALIDARG;

    ad = (A690_ADAPTER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ad));
    if (!ad)
        return E_OUTOFMEMORY;

    ad->Magic = A690_ADAPTER_MAGIC;
    ad->hRTAdapter = pOpenData->hRTAdapter;
    ad->Interface = pOpenData->Interface;
    ad->Version = pOpenData->Version;

    pOpenData->hAdapter.pDrvPrivate = ad;
    pOpenData->pAdapterFuncs->pfnCalcPrivateDeviceSize = A690CalcPrivateDeviceSize;
    pOpenData->pAdapterFuncs->pfnCreateDevice = A690CreateDevice;
    pOpenData->pAdapterFuncs->pfnCloseAdapter = A690CloseAdapter;

    A690Log("OpenAdapter ok");
    return S_OK;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved)
{
    UNREFERENCED_PARAMETER(hModule);
    UNREFERENCED_PARAMETER(reason);
    UNREFERENCED_PARAMETER(reserved);
    return TRUE;
}

__declspec(dllexport) HRESULT APIENTRY
OpenAdapter10(D3D10DDIARG_OPENADAPTER *pOpenData)
{
    A690Log("OpenAdapter10");
    if (!pOpenData)
        return E_INVALIDARG;
    switch (pOpenData->Interface) {
    case D3D10_0_DDI_INTERFACE_VERSION:
    case D3D10_0_x_DDI_INTERFACE_VERSION:
    case D3D10_0_7_DDI_INTERFACE_VERSION:
    case D3D10_1_DDI_INTERFACE_VERSION:
    case D3D10_1_x_DDI_INTERFACE_VERSION:
    case D3D10_1_7_DDI_INTERFACE_VERSION:
    case D3D11_0_DDI_INTERFACE_VERSION:
    case D3D11_0_7_DDI_INTERFACE_VERSION:
    case D3D11_1_DDI_INTERFACE_VERSION:
        break;
    default:
        return E_FAIL;
    }
    return A690OpenAdapterCommon(pOpenData);
}

__declspec(dllexport) HRESULT APIENTRY
OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *pOpenData)
{
    HRESULT hr;
    A690Log("OpenAdapter10_2");
    hr = A690OpenAdapterCommon(pOpenData);
    if (SUCCEEDED(hr)) {
        pOpenData->pAdapterFuncs_2->pfnGetSupportedVersions = A690GetSupportedVersions;
        pOpenData->pAdapterFuncs_2->pfnGetCaps = A690GetCaps;
    }
    return hr;
}
