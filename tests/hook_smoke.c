/* Loads hlmod_hook.dll into this process in test mode and checks that the IAT hooks
 * neutralise what a test must never do: SetForegroundWindow(NULL) (normally fails)
 * and, with HLMOD_MUTE, waveOutOpen (normally succeeds; asked with WAVE_FORMAT_QUERY,
 * so no audio device is opened even if the hook did not work).
 * Harmless: no window, no cursor, no clipping, no sound. usage: hook_smoke <dll> */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>

/* noinline: otherwise the compiler hoists the IAT load out of the polling loop */
__attribute__((noinline)) static int try_call(void) { return SetForegroundWindow(NULL) != 0; }
__attribute__((noinline)) static int try_wave(void)
{
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0 };
    return waveOutOpen(NULL, WAVE_MAPPER, &f, 0, 0, WAVE_FORMAT_QUERY) != MMSYSERR_NOERROR; /* hooked: NODRIVER */
}

int main(int argc, char **argv)
{
    HMODULE h;
    int i, hooked = 0, muted = 0;
    if (argc < 2) return 64;
    SetEnvironmentVariableA("HLMOD_TEST", "1");
    SetEnvironmentVariableA("HLMOD_NO_INPUT_CAPTURE", "1");
    SetEnvironmentVariableA("HLMOD_MUTE", "1");
    h = LoadLibraryA(argv[1]);
    if (!h) { printf("FAIL: cannot load %s (%lu)\n", argv[1], GetLastError()); return 1; }
    for (i = 0; i < 20 && !(hooked && muted); i++) { /* scan thread runs every 500 ms */
        Sleep(250);
        hooked = hooked || try_call();
        muted = muted || try_wave();
    }
    printf("hook smoke: %s (SetForegroundWindow neutralised)\n", hooked ? "ok" : "FAIL");
    printf("hook smoke: %s (waveOutOpen refused with HLMOD_MUTE)\n", muted ? "ok" : "FAIL");
    return (hooked && muted) ? 0 : 1;
}
