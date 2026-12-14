/* Test-mode helpers for the launcher (AGENTS.md sectie 8):
 * - find the game window of a PID,
 * - capture ONLY that window (PrintWindow, PW_RENDERFULLCONTENT) to a .bmp,
 * - mute every audio session of that PID (belt and braces on top of -nosound),
 * - close it gracefully (WM_CLOSE). Never touches other windows or the desktop. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <stdio.h>
#include "hlmod_common.h"
#include "testwin.h"

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

typedef struct { DWORD pid; HWND best; LONG area; } find_ctx;

static BOOL CALLBACK enum_cb(HWND w, LPARAM lp)
{
    find_ctx *c = (find_ctx *)lp;
    DWORD pid = 0;
    RECT r;
    LONG a;
    GetWindowThreadProcessId(w, &pid);
    if (pid != c->pid || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    if (!GetClientRect(w, &r)) return TRUE;
    a = (r.right - r.left) * (r.bottom - r.top);
    if (a > c->area) { c->area = a; c->best = w; }
    return TRUE;
}

HWND tw_find_window(DWORD pid)
{
    find_ctx c = { pid, NULL, 0 };
    EnumWindows(enum_cb, (LPARAM)&c);
    return c.area >= 64 * 64 ? c.best : NULL;
}

int tw_capture(HWND w, const wchar_t *path)
{
    RECT r;
    int cw, ch, ok = 0;
    HDC wdc, mdc;
    HBITMAP bmp, old;
    BITMAPINFOHEADER bi;
    BITMAPFILEHEADER bf;
    void *bits = NULL;
    HANDLE f;
    DWORD wr, size;
    if (!GetWindowRect(w, &r)) return 0;
    cw = r.right - r.left;
    ch = r.bottom - r.top;
    if (cw <= 0 || ch <= 0) return 0;
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi;
    bi.biWidth = cw;
    bi.biHeight = ch; /* bottom-up */
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    wdc = GetDC(NULL); /* only used as a compatible DC, nothing is read from the screen */
    mdc = CreateCompatibleDC(wdc);
    bmp = CreateDIBSection(wdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, wdc);
    if (!mdc || !bmp) { if (mdc) DeleteDC(mdc); if (bmp) DeleteObject(bmp); return 0; }
    old = SelectObject(mdc, bmp);
    if (PrintWindow(w, mdc, PW_RENDERFULLCONTENT)) {
        GdiFlush();
        size = (DWORD)cw * (DWORD)ch * 4;
        memset(&bf, 0, sizeof bf);
        bf.bfType = 0x4D42;
        bf.bfOffBits = sizeof bf + sizeof bi;
        bf.bfSize = bf.bfOffBits + size;
        f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            ok = WriteFile(f, &bf, sizeof bf, &wr, NULL) && WriteFile(f, &bi, sizeof bi, &wr, NULL) &&
                 WriteFile(f, bits, size, &wr, NULL) && wr == size;
            CloseHandle(f);
        }
    }
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
    return ok;
}

/* GUIDs spelled out: not every mingw uuid lib carries the audio policy ones. */
DEFINE_GUID(HL_CLSID_MMDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
DEFINE_GUID(HL_IID_IMMDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
DEFINE_GUID(HL_IID_IAudioSessionManager2, 0x77AA99A0, 0x1BD6, 0x484F, 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F);
DEFINE_GUID(HL_IID_IAudioSessionControl2, 0xBFB7FF88, 0x7239, 0x4FC9, 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D);
DEFINE_GUID(HL_IID_ISimpleAudioVolume, 0x87CE5498, 0x68D6, 0x44E5, 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8);

int tw_mute_pid(DWORD pid)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    IAudioSessionManager2 *mgr = NULL;
    IAudioSessionEnumerator *se = NULL;
    int i, count = 0, found = 0;
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(CoCreateInstance(&HL_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &HL_IID_IMMDeviceEnumerator, (void **)&en)))
        goto done;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev))) goto done;
    if (FAILED(IMMDevice_Activate(dev, &HL_IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr))) goto done;
    if (FAILED(IAudioSessionManager2_GetSessionEnumerator(mgr, &se))) goto done;
    if (FAILED(IAudioSessionEnumerator_GetCount(se, &count))) goto done;
    for (i = 0; i < count; i++) {
        IAudioSessionControl *ctl = NULL;
        IAudioSessionControl2 *ctl2 = NULL;
        ISimpleAudioVolume *vol = NULL;
        DWORD spid = 0;
        if (FAILED(IAudioSessionEnumerator_GetSession(se, i, &ctl))) continue;
        if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &HL_IID_IAudioSessionControl2, (void **)&ctl2)) &&
            SUCCEEDED(IAudioSessionControl2_GetProcessId(ctl2, &spid)) && spid == pid) {
            BOOL m = FALSE;
            found++;
            if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &HL_IID_ISimpleAudioVolume, (void **)&vol))) {
                if (SUCCEEDED(ISimpleAudioVolume_GetMute(vol, &m)) && !m) {
                    ISimpleAudioVolume_SetMute(vol, TRUE, NULL);
                    hl_log("audio: pid %lu had an audio session; muted it", pid);
                }
                ISimpleAudioVolume_Release(vol);
            }
        }
        if (ctl2) IAudioSessionControl2_Release(ctl2);
        IAudioSessionControl_Release(ctl);
    }
done:
    if (se) IAudioSessionEnumerator_Release(se);
    if (mgr) IAudioSessionManager2_Release(mgr);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    if (SUCCEEDED(co)) CoUninitialize();
    return found;
}

void tw_close(HWND w)
{
    if (w) PostMessageW(w, WM_CLOSE, 0, 0);
}
