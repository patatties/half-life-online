#ifndef HLMOD_TESTWIN_H
#define HLMOD_TESTWIN_H
#include <windows.h>

/* Largest visible, unowned top-level window of `pid` (NULL if none yet). */
HWND tw_find_window(DWORD pid);
/* PrintWindow(PW_RENDERFULLCONTENT) of that one window into a 32-bit .bmp. */
int tw_capture(HWND w, const wchar_t *path);
/* Mutes every audio session of `pid` on the default render device.
 * Returns the number of sessions the process has (0 = it makes no sound). */
int tw_mute_pid(DWORD pid);
/* Asks the window to close (WM_CLOSE); no focus change. */
void tw_close(HWND w);

#endif
