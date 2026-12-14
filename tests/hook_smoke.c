/* Loads hlmod_hook.dll into this process in test mode and checks that the
 * user32 IAT hook neutralises SetForegroundWindow (NULL would normally fail).
 * Harmless: no window, no cursor, no clipping. usage: hook_smoke <dll> */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

/* noinline: otherwise the compiler hoists the IAT load out of the polling loop */
__attribute__((noinline)) static int try_call(void) { return SetForegroundWindow(NULL) != 0; }

int main(int argc, char **argv)
{
    HMODULE h;
    int i, hooked = 0;
    if (argc < 2) return 64;
    SetEnvironmentVariableA("HLMOD_TEST", "1");
    SetEnvironmentVariableA("HLMOD_NO_INPUT_CAPTURE", "1");
    h = LoadLibraryA(argv[1]);
    if (!h) { printf("FAIL: cannot load %s (%lu)\n", argv[1], GetLastError()); return 1; }
    for (i = 0; i < 20 && !hooked; i++) { /* scan thread runs every 500 ms */
        Sleep(250);
        hooked = try_call();
    }
    printf("%s\n", hooked ? "hook smoke: ok (SetForegroundWindow neutralised)" : "FAIL: not neutralised");
    return hooked ? 0 : 1;
}
