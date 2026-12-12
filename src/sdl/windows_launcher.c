/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR arguments, int show)
{
    (void)instance;
    (void)previous;
    (void)arguments;
    (void)show;
    wchar_t app[32768];
    const DWORD capacity = (DWORD)(sizeof(app) / sizeof(*app));
    const wchar_t filename[] = L"sixel-desktop.exe";
    DWORD length = GetModuleFileNameW(NULL, app, capacity);
    if (length && length < capacity) {
        wchar_t *basename = wcsrchr(app, L'\\');
        if (basename && (size_t)(basename + 1 - app) + sizeof(filename) / sizeof(*filename) <= capacity) {
            wcscpy(basename + 1, filename);
            wchar_t command[32770];
            length = (DWORD)wcslen(app);
            command[0] = L'"';
            wmemcpy(command + 1, app, length);
            command[length + 1] = L'"';
            command[length + 2] = L'\0';
            STARTUPINFOW startup = {0};
            PROCESS_INFORMATION process;
            startup.cb = sizeof(startup);
            if (CreateProcessW(app, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                               NULL, NULL, &startup, &process)) {
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
                return 0;
            }
        }
    }
    MessageBoxW(NULL, L"Could not start sixel-desktop. Reinstall it from the download page.",
                L"sixel-desktop", MB_OK | MB_ICONERROR);
    return 1;
}
