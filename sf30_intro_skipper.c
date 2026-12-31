/*
 * SF30th Anniversary Collection - Intro Skipper
 *
 * Patches or reverts 1 byte in Bundle\bundleMain.mbundle inside SplashScreens.plist:
 *   0xA4 -> 0xA0  (changes bplist00 "splashScreens" ARRAY(4) to ARRAY(0))
 *
 * Build with MinGW:
 *   windres resource.rc -O coff -o resource.o
 *   gcc -Wall -Wextra -O2 -s -mwindows -static-libgcc sf30_intro_skipper.c resource.o -o SF30IntroSkipper.exe -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -ladvapi32
 */

#define _WIN32_WINNT 0x0600
#define _WIN32_IE    0x0600
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"

/* ---------------- Patch Constants ---------------- */

#define KNOWN_PATCH_OFFSET  0x1245FF62LL
#define BYTE_VANILLA        0xA4
#define BYTE_PATCHED        0xA0
#define SCAN_CHUNK_SIZE     (1024 * 1024)
#define CONTEXT_LOOKBACK    128

/* Unique 25-byte tail right after the array-length marker byte */
static const uint8_t SIG_TAIL[25] = {
    0x00, 0x00, 0x00, 0x09,
    0x00, 0x00, 0x00, 0x0D,
    0x00, 0x00, 0x00, 0x0F,
    0x00, 0x00, 0x00, 0x11,
    0xD1, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x12
};

static const char CONTEXT_MARKER[] = "IntroSplashScreen";

typedef enum {
    STATE_NO_FILE = 0,
    STATE_OPEN_ERR,
    STATE_NOT_FOUND,
    STATE_VANILLA,
    STATE_PATCHED
} PatchState;

/* ---------------- Layout Constants ---------------- */

#define CLIENT_W  470
#define CLIENT_H  340

/* ---------------- Global State ---------------- */

static HINSTANCE   g_hInst          = NULL;
static HWND        g_hwndMain       = NULL;
static HWND        g_hwndPathEdit   = NULL;
static HWND        g_hwndBrowseBtn  = NULL;
static HWND        g_hwndStateVal   = NULL;
static HWND        g_hwndOffsetVal  = NULL;
static HWND        g_hwndByteVal    = NULL;
static HWND        g_hwndRefreshBtn = NULL;
static HWND        g_hwndApplyBtn   = NULL;
static HWND        g_hwndRevertBtn  = NULL;
static HWND        g_hwndAboutBtn   = NULL;
static HWND        g_hwndExitBtn    = NULL;
static HWND        g_hwndLogEdit    = NULL;
static HWND        g_hwndStatusBar  = NULL;

static HFONT       g_hFontUI        = NULL;
static HFONT       g_hFontUIBold    = NULL;
static HFONT       g_hFontMono      = NULL;

static wchar_t     g_bundlePath[MAX_PATH * 2] = L"";
static PatchState  g_state          = STATE_NO_FILE;
static int64_t     g_patchOffset    = -1;
static uint8_t     g_currentByte    = 0;
static int64_t     g_fileSize       = 0;
static DWORD       g_lastWinErr     = 0;
static wchar_t     g_logBuf[8192]   = L"";

/* ---------------- Logging Helpers ---------------- */

static void LogClear(void)
{
    g_logBuf[0] = L'\0';
    if (g_hwndLogEdit) {
        SetWindowTextW(g_hwndLogEdit, g_logBuf);
    }
}

static void LogAppend(const wchar_t *msg)
{
    size_t curLen = wcslen(g_logBuf);
    size_t addLen = wcslen(msg);
    if (curLen + addLen + 4 >= (sizeof(g_logBuf) / sizeof(g_logBuf[0]))) {
        const wchar_t *half = wcschr(g_logBuf + (curLen / 2), L'\n');
        if (half) {
            memmove(g_logBuf, half + 1, (wcslen(half + 1) + 1) * sizeof(wchar_t));
            curLen = wcslen(g_logBuf);
        } else {
            g_logBuf[0] = L'\0';
            curLen = 0;
        }
    }
    if (curLen > 0) {
        wcscat(g_logBuf, L"\r\n");
    }
    wcscat(g_logBuf, msg);

    if (g_hwndLogEdit) {
        SetWindowTextW(g_hwndLogEdit, g_logBuf);
        int len = GetWindowTextLengthW(g_hwndLogEdit);
        SendMessageW(g_hwndLogEdit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageW(g_hwndLogEdit, EM_SCROLLCARET, 0, 0);
    }
}

static void LogAppendFmt(const wchar_t *fmt, ...)
{
    wchar_t line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(line, (sizeof(line) / sizeof(line[0])) - 1, fmt, ap);
    va_end(ap);
    line[(sizeof(line) / sizeof(line[0])) - 1] = L'\0';
    LogAppend(line);
}

/* ---------------- File & Process Helpers ---------------- */

static BOOL FileExistsW(const wchar_t *path)
{
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL IsGameRunning(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    BOOL found = FALSE;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"SF30thAnniversaryCollection.exe") == 0) {
                found = TRUE;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static BOOL AutoDetectBundle(wchar_t *outPath, size_t outCap)
{
    wchar_t exePath[MAX_PATH * 2];
    wchar_t candidate[MAX_PATH * 2];

    if (GetModuleFileNameW(NULL, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0]))) > 0) {
        wchar_t *slash = wcsrchr(exePath, L'\\');
        if (slash) {
            *slash = L'\0';
            /* 1. .\Bundle\bundleMain.mbundle */
            _snwprintf(candidate, outCap - 1, L"%ls\\Bundle\\bundleMain.mbundle", exePath);
            candidate[outCap - 1] = L'\0';
            if (FileExistsW(candidate)) {
                wcsncpy(outPath, candidate, outCap - 1);
                outPath[outCap - 1] = L'\0';
                return TRUE;
            }
            /* 2. .\bundleMain.mbundle */
            _snwprintf(candidate, outCap - 1, L"%ls\\bundleMain.mbundle", exePath);
            candidate[outCap - 1] = L'\0';
            if (FileExistsW(candidate)) {
                wcsncpy(outPath, candidate, outCap - 1);
                outPath[outCap - 1] = L'\0';
                return TRUE;
            }
            /* 3. ..\Bundle\bundleMain.mbundle */
            wchar_t *parentSlash = wcsrchr(exePath, L'\\');
            if (parentSlash) {
                *parentSlash = L'\0';
                _snwprintf(candidate, outCap - 1, L"%ls\\Bundle\\bundleMain.mbundle", exePath);
                candidate[outCap - 1] = L'\0';
                if (FileExistsW(candidate)) {
                    wcsncpy(outPath, candidate, outCap - 1);
                    outPath[outCap - 1] = L'\0';
                    return TRUE;
                }
            }
        }
    }

    /* 4. Steam install path from registry */
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t steamPath[MAX_PATH];
        DWORD type = 0;
        DWORD cb = sizeof(steamPath) - sizeof(wchar_t);
        if (RegQueryValueExW(hKey, L"SteamPath", NULL, &type, (LPBYTE)steamPath, &cb) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
            steamPath[cb / sizeof(wchar_t)] = L'\0';
            for (wchar_t *p = steamPath; *p; ++p) {
                if (*p == L'/') *p = L'\\';
            }
            _snwprintf(candidate, outCap - 1,
                L"%ls\\steamapps\\common\\Street Fighter 30th Anniversary Collection\\Bundle\\bundleMain.mbundle",
                steamPath);
            candidate[outCap - 1] = L'\0';
            if (FileExistsW(candidate)) {
                RegCloseKey(hKey);
                wcsncpy(outPath, candidate, outCap - 1);
                outPath[outCap - 1] = L'\0';
                return TRUE;
            }
        }
        RegCloseKey(hKey);
    }

    /* 5. Standard Steam paths */
    static const wchar_t *defaults[] = {
        L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Street Fighter 30th Anniversary Collection\\Bundle\\bundleMain.mbundle",
        L"C:\\Program Files\\Steam\\steamapps\\common\\Street Fighter 30th Anniversary Collection\\Bundle\\bundleMain.mbundle"
    };
    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); ++i) {
        if (FileExistsW(defaults[i])) {
            wcsncpy(outPath, defaults[i], outCap - 1);
            outPath[outCap - 1] = L'\0';
            return TRUE;
        }
    }

    return FALSE;
}

/* ---------------- Signature Verification & Scanning ---------------- */

static BOOL ContainsBytes(const uint8_t *hay, size_t hayLen, const char *needle, size_t needleLen)
{
    if (needleLen == 0 || hayLen < needleLen) return FALSE;
    for (size_t i = 0; i + needleLen <= hayLen; ++i) {
        if (hay[i] == (uint8_t)needle[0] && memcmp(hay + i, needle, needleLen) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL VerifyAtOffset(HANDLE hFile, int64_t fileSize, int64_t candidateOffset, uint8_t *outByte)
{
    if (candidateOffset < CONTEXT_LOOKBACK || candidateOffset + 26 > fileSize) {
        return FALSE;
    }

    uint8_t buf[CONTEXT_LOOKBACK + 26];
    LARGE_INTEGER li;
    li.QuadPart = candidateOffset - CONTEXT_LOOKBACK;
    if (!SetFilePointerEx(hFile, li, NULL, FILE_BEGIN)) {
        return FALSE;
    }

    DWORD bytesRead = 0;
    if (!ReadFile(hFile, buf, sizeof(buf), &bytesRead, NULL) || bytesRead != sizeof(buf)) {
        return FALSE;
    }

    uint8_t b = buf[CONTEXT_LOOKBACK];
    if (b != BYTE_VANILLA && b != BYTE_PATCHED) {
        return FALSE;
    }
    if (memcmp(buf + CONTEXT_LOOKBACK + 1, SIG_TAIL, sizeof(SIG_TAIL)) != 0) {
        return FALSE;
    }
    if (!ContainsBytes(buf, CONTEXT_LOOKBACK, CONTEXT_MARKER, sizeof(CONTEXT_MARKER) - 1)) {
        return FALSE;
    }

    *outByte = b;
    return TRUE;
}

static BOOL ScanBundleForSignature(HANDLE hFile, int64_t fileSize, int64_t *outOffset, uint8_t *outByte)
{
    const size_t overlap = 32;
    uint8_t *buf = (uint8_t *)malloc(SCAN_CHUNK_SIZE + overlap);
    if (!buf) {
        return FALSE;
    }

    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    SetFilePointerEx(hFile, zero, NULL, FILE_BEGIN);

    int64_t basePos = 0;
    size_t carry = 0;
    BOOL found = FALSE;

    while (basePos < fileSize) {
        DWORD bytesRead = 0;
        if (!ReadFile(hFile, buf + carry, SCAN_CHUNK_SIZE, &bytesRead, NULL) || bytesRead == 0) {
            break;
        }
        size_t total = carry + bytesRead;
        int64_t chunkStartOffset = basePos - (int64_t)carry;

        if (total >= 26) {
            for (size_t i = 0; i + 26 <= total; ++i) {
                uint8_t b = buf[i];
                if ((b == BYTE_VANILLA || b == BYTE_PATCHED) &&
                    buf[i + 1] == 0x00 && buf[i + 4] == 0x09 &&
                    memcmp(buf + i + 1, SIG_TAIL, sizeof(SIG_TAIL)) == 0) {
                    int64_t cand = chunkStartOffset + (int64_t)i;
                    LARGE_INTEGER curPos, zeroMove;
                    zeroMove.QuadPart = 0;
                    SetFilePointerEx(hFile, zeroMove, &curPos, FILE_CURRENT);

                    uint8_t verifiedByte = 0;
                    if (VerifyAtOffset(hFile, fileSize, cand, &verifiedByte)) {
                        *outOffset = cand;
                        *outByte = verifiedByte;
                        found = TRUE;
                        break;
                    }
                    SetFilePointerEx(hFile, curPos, NULL, FILE_BEGIN);
                }
            }
        }

        if (found) break;

        basePos += bytesRead;
        if (total >= overlap) {
            memmove(buf, buf + total - overlap, overlap);
            carry = overlap;
        } else {
            carry = total;
        }
    }

    free(buf);
    return found;
}

/* ---------------- Core Inspect / Patch / Revert ---------------- */

static void UpdateUIState(void);
static void FocusDefaultAction(void);

static void InspectBundle(BOOL verboseLog)
{
    g_patchOffset = -1;
    g_currentByte = 0;
    g_fileSize    = 0;
    g_lastWinErr  = 0;

    if (g_bundlePath[0] == L'\0' || !FileExistsW(g_bundlePath)) {
        g_state = STATE_NO_FILE;
        if (verboseLog) {
            LogAppend(L"bundleMain.mbundle not found. Click Browse... to locate it.");
        }
        UpdateUIState();
        return;
    }

    HANDLE hFile = CreateFileW(
        g_bundlePath,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (hFile == INVALID_HANDLE_VALUE) {
        g_lastWinErr = GetLastError();
        g_state = STATE_OPEN_ERR;
        if (verboseLog) {
            LogAppendFmt(L"Error: Could not open file (Win32 error %lu).", g_lastWinErr);
        }
        UpdateUIState();
        return;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(hFile, &fsz)) {
        g_lastWinErr = GetLastError();
        CloseHandle(hFile);
        g_state = STATE_OPEN_ERR;
        UpdateUIState();
        return;
    }
    g_fileSize = fsz.QuadPart;

    uint8_t foundByte = 0;
    int64_t foundOff  = -1;

    if (VerifyAtOffset(hFile, g_fileSize, KNOWN_PATCH_OFFSET, &foundByte)) {
        foundOff = KNOWN_PATCH_OFFSET;
    } else {
        if (verboseLog) {
            LogAppend(L"Not at default offset 0x1245FF62; scanning bundle...");
        }
        HCURSOR hOld = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
        if (ScanBundleForSignature(hFile, g_fileSize, &foundOff, &foundByte)) {
            if (verboseLog) {
                LogAppendFmt(L"Found signature at 0x%I64X.", foundOff);
            }
        }
        SetCursor(hOld);
    }

    CloseHandle(hFile);

    if (foundOff < 0) {
        g_state = STATE_NOT_FOUND;
        if (verboseLog) {
            LogAppend(L"Error: SplashScreens.plist signature not found in this file.");
        }
    } else {
        g_patchOffset = foundOff;
        g_currentByte = foundByte;
        g_state = (foundByte == BYTE_PATCHED) ? STATE_PATCHED : STATE_VANILLA;
        if (verboseLog) {
            LogAppendFmt(
                L"Verified at 0x%I64X -> byte 0x%02X (%ls).",
                g_patchOffset,
                (unsigned)g_currentByte,
                (g_state == STATE_PATCHED) ? L"Patched" : L"Vanilla"
            );
        }
    }

    UpdateUIState();
}

static void PerformPatchAction(BOOL applyPatch)
{
    const uint8_t expectedOld = applyPatch ? BYTE_VANILLA : BYTE_PATCHED;
    const uint8_t targetNew   = applyPatch ? BYTE_PATCHED : BYTE_VANILLA;
    const wchar_t *actionName = applyPatch ? L"Apply Patch" : L"Revert Patch";

    if (g_bundlePath[0] == L'\0' || g_patchOffset < 0) {
        MessageBoxW(g_hwndMain, L"No valid bundleMain.mbundle file is selected.", actionName, MB_OK | MB_ICONWARNING);
        return;
    }

    if (IsGameRunning()) {
        LogAppend(L"Game is currently running. Close SF30thAnniversaryCollection.exe first.");
        MessageBoxW(
            g_hwndMain,
            L"Street Fighter 30th Anniversary Collection is currently running.\n\n"
            L"Please close the game before patching or reverting.",
            actionName,
            MB_OK | MB_ICONWARNING
        );
        return;
    }

    HANDLE hFile = CreateFileW(
        g_bundlePath,
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (hFile == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        LogAppendFmt(L"Error: Cannot open bundle for writing (Win32 error %lu).", err);
        if (err == ERROR_ACCESS_DENIED) {
            MessageBoxW(
                g_hwndMain,
                L"Access denied while opening bundleMain.mbundle for writing.\n\n"
                L"Try running SF30IntroSkipper.exe as administrator, and ensure\n"
                L"the file is not marked Read-Only.",
                actionName,
                MB_OK | MB_ICONERROR
            );
        } else if (err == ERROR_SHARING_VIOLATION) {
            MessageBoxW(
                g_hwndMain,
                L"bundleMain.mbundle is currently in use by another program.\n\n"
                L"Close the game or any editor holding the file and try again.",
                actionName,
                MB_OK | MB_ICONERROR
            );
        } else {
            wchar_t msg[256];
            _snwprintf(msg, 255, L"Failed to open bundleMain.mbundle for writing (Win32 error %lu).", err);
            msg[255] = L'\0';
            MessageBoxW(g_hwndMain, msg, actionName, MB_OK | MB_ICONERROR);
        }
        return;
    }

    LARGE_INTEGER fsz;
    uint8_t curByte = 0;
    if (!GetFileSizeEx(hFile, &fsz) || !VerifyAtOffset(hFile, fsz.QuadPart, g_patchOffset, &curByte)) {
        CloseHandle(hFile);
        LogAppend(L"Error: Pre-write signature check failed. No bytes were changed.");
        MessageBoxW(g_hwndMain, L"Pre-write verification failed. No bytes were modified.", actionName, MB_OK | MB_ICONERROR);
        InspectBundle(FALSE);
        return;
    }

    if (curByte != expectedOld) {
        CloseHandle(hFile);
        LogAppendFmt(L"Byte at 0x%I64X is already 0x%02X; no write needed.", g_patchOffset, (unsigned)curByte);
        InspectBundle(FALSE);
        return;
    }

    LARGE_INTEGER li;
    li.QuadPart = g_patchOffset;
    DWORD written = 0;
    BOOL ok = SetFilePointerEx(hFile, li, NULL, FILE_BEGIN) &&
              WriteFile(hFile, &targetNew, 1, &written, NULL) &&
              written == 1 &&
              FlushFileBuffers(hFile);

    if (!ok) {
        DWORD err = GetLastError();
        CloseHandle(hFile);
        LogAppendFmt(L"Error: Write failed (Win32 error %lu).", err);
        MessageBoxW(g_hwndMain, L"Failed while writing byte to bundleMain.mbundle.", actionName, MB_OK | MB_ICONERROR);
        InspectBundle(FALSE);
        return;
    }

    uint8_t verifyByte = 0;
    BOOL verified = VerifyAtOffset(hFile, fsz.QuadPart, g_patchOffset, &verifyByte) && (verifyByte == targetNew);
    CloseHandle(hFile);

    if (verified) {
        g_currentByte = verifyByte;
        g_state = applyPatch ? STATE_PATCHED : STATE_VANILLA;
        LogAppendFmt(
            L"%ls succeeded at 0x%I64X: 0x%02X -> 0x%02X (verified).",
            applyPatch ? L"Patch" : L"Revert",
            g_patchOffset,
            (unsigned)expectedOld,
            (unsigned)targetNew
        );
        UpdateUIState();
        FocusDefaultAction();
        MessageBoxW(
            g_hwndMain,
            applyPatch
                ? L"Intro Skipper patch applied successfully.\n\n"
                  L"Startup splash screens will now be skipped."
                : L"Original SplashScreens.plist byte restored.\n\n"
                  L"bundleMain.mbundle is back to its vanilla state.",
            actionName,
            MB_OK | MB_ICONINFORMATION
        );
    } else {
        LogAppend(L"Error: Post-write verification mismatch.");
        InspectBundle(FALSE);
        MessageBoxW(g_hwndMain, L"Post-write verification failed.", actionName, MB_OK | MB_ICONERROR);
    }
}

/* ---------------- UI State Updates ---------------- */

static void UpdateUIState(void)
{
    if (g_hwndPathEdit) {
        SetWindowTextW(g_hwndPathEdit, g_bundlePath[0] ? g_bundlePath : L"(not selected)");
    }

    const wchar_t *stateStr = L"Unknown";
    wchar_t offsetStr[128];
    wchar_t byteStr[128];
    const wchar_t *sbLeft = L"Ready";

    switch (g_state) {
        case STATE_PATCHED:
            stateStr = L"Patched (Intro Skip Active)";
            _snwprintf(offsetStr, 127, L"0x%08I64X  (SplashScreens.plist + 0x1A1)", g_patchOffset);
            _snwprintf(byteStr,   127, L"0x%02X  (\"splashScreens\": [])", (unsigned)g_currentByte);
            sbLeft = L"Ready - Patch active";
            break;
        case STATE_VANILLA:
            stateStr = L"Vanilla (Original 4 Splash Screens)";
            _snwprintf(offsetStr, 127, L"0x%08I64X  (SplashScreens.plist + 0x1A1)", g_patchOffset);
            _snwprintf(byteStr,   127, L"0x%02X  (\"splashScreens\": [4 items])", (unsigned)g_currentByte);
            sbLeft = L"Ready - Vanilla file detected";
            break;
        case STATE_NO_FILE:
            stateStr = L"Not found (select bundleMain.mbundle)";
            wcscpy(offsetStr, L"-");
            wcscpy(byteStr,   L"-");
            sbLeft = L"Select Bundle\\bundleMain.mbundle via Browse...";
            break;
        case STATE_OPEN_ERR:
            stateStr = L"Cannot open file";
            _snwprintf(offsetStr, 127, L"Win32 Error %lu", g_lastWinErr);
            wcscpy(byteStr,   L"-");
            sbLeft = L"Error opening file";
            break;
        case STATE_NOT_FOUND:
        default:
            stateStr = L"Unrecognized or unsupported file";
            wcscpy(offsetStr, L"Signature not found");
            wcscpy(byteStr,   L"-");
            sbLeft = L"Signature not found";
            break;
    }
    offsetStr[127] = L'\0';
    byteStr[127]   = L'\0';

    if (g_hwndStateVal)  SetWindowTextW(g_hwndStateVal,  stateStr);
    if (g_hwndOffsetVal) SetWindowTextW(g_hwndOffsetVal, offsetStr);
    if (g_hwndByteVal)   SetWindowTextW(g_hwndByteVal,   byteStr);

    if (g_hwndApplyBtn)  EnableWindow(g_hwndApplyBtn,  g_state == STATE_VANILLA);
    if (g_hwndRevertBtn) EnableWindow(g_hwndRevertBtn, g_state == STATE_PATCHED);

    if (g_hwndStatusBar) {
        SendMessageW(g_hwndStatusBar, SB_SETTEXTW, 0, (LPARAM)sbLeft);
        wchar_t sbRight[64];
        if (g_fileSize > 0) {
            double mb = (double)g_fileSize / (1024.0 * 1024.0);
            _snwprintf(sbRight, 63, L"Size: %.1f MB", mb);
        } else {
            wcscpy(sbRight, L"Size: -");
        }
        sbRight[63] = L'\0';
        SendMessageW(g_hwndStatusBar, SB_SETTEXTW, 1, (LPARAM)sbRight);
    }
}

static void FocusDefaultAction(void)
{
    if (g_state == STATE_VANILLA && g_hwndApplyBtn) {
        SetFocus(g_hwndApplyBtn);
    } else if (g_state == STATE_PATCHED && g_hwndRevertBtn) {
        SetFocus(g_hwndRevertBtn);
    } else if (g_hwndBrowseBtn) {
        SetFocus(g_hwndBrowseBtn);
    }
}

/* ---------------- Actions ---------------- */

static void OnBrowseFile(void)
{
    wchar_t fileBuf[MAX_PATH * 2];
    wcsncpy(fileBuf, g_bundlePath, (sizeof(fileBuf) / sizeof(fileBuf[0])) - 1);
    fileBuf[(sizeof(fileBuf) / sizeof(fileBuf[0])) - 1] = L'\0';

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = g_hwndMain;
    ofn.lpstrFilter = L"SF30th Main Bundle (bundleMain.mbundle)\0bundleMain.mbundle\0"
                      L"MBundle Archives (*.mbundle)\0*.mbundle\0"
                      L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = (DWORD)(sizeof(fileBuf) / sizeof(fileBuf[0]));
    ofn.lpstrTitle  = L"Select bundleMain.mbundle";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (GetOpenFileNameW(&ofn)) {
        wcsncpy(g_bundlePath, fileBuf, (sizeof(g_bundlePath) / sizeof(g_bundlePath[0])) - 1);
        g_bundlePath[(sizeof(g_bundlePath) / sizeof(g_bundlePath[0])) - 1] = L'\0';
        LogAppendFmt(L"Selected: %ls", g_bundlePath);
        InspectBundle(TRUE);
        FocusDefaultAction();
    }
}

static void OnAbout(void)
{
    MessageBoxW(
        g_hwndMain,
        L"Street Fighter 30th Anniversary Collection - Intro Skipper v1.0\n\n"
        L"Modifies 1 byte in Bundle\\bundleMain.mbundle inside the embedded\n"
        L"SplashScreens.plist (bplist00 array length):\n"
        L"  - Vanilla: 0xA4 (4 unskippable 5-second splash screens)\n"
        L"  - Patched: 0xA0 (0 splash screens)\n\n"
        L"Does not modify SF30thAnniversaryCollection.exe or change bundle\n"
        L"size/offsets. Verifies a unique 26-byte signature before writing.",
        L"About",
        MB_OK | MB_ICONINFORMATION
    );
}

/* ---------------- Font & Control Creation Helpers ---------------- */

static void CreateAppFonts(void)
{
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);

    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        g_hFontUI = CreateFontIndirectW(&ncm.lfMessageFont);
        LOGFONTW boldLf = ncm.lfMessageFont;
        boldLf.lfWeight = FW_SEMIBOLD;
        g_hFontUIBold = CreateFontIndirectW(&boldLf);
    }

    if (!g_hFontUI) {
        g_hFontUI = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }
    if (!g_hFontUIBold) {
        g_hFontUIBold = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }

    g_hFontMono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!g_hFontMono) {
        g_hFontMono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, L"Courier New");
    }
}

static HWND MakeControl(DWORD exStyle, const wchar_t *cls, const wchar_t *text,
                        DWORD style, int x, int y, int w, int h, HWND parent, int id, HFONT font)
{
    HWND hw = CreateWindowExW(exStyle, cls, text, style, x, y, w, h,
                              parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    if (hw && font) {
        SendMessageW(hw, WM_SETFONT, (WPARAM)font, FALSE);
    }
    return hw;
}

/* ---------------- Window Procedure ---------------- */

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
        case WM_CREATE: {
            CreateAppFonts();

            /* Group 1: Bundle File */
            MakeControl(0, L"BUTTON", L"Bundle File (bundleMain.mbundle)",
                WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                12, 10, 446, 58, hwnd, 0, g_hFontUI);

            g_hwndPathEdit = MakeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_READONLY | ES_AUTOHSCROLL,
                24, 32, 338, 23, hwnd, IDC_PATH_EDIT, g_hFontUI);

            g_hwndBrowseBtn = MakeControl(0, L"BUTTON", L"&Browse...",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                370, 31, 76, 25, hwnd, IDC_BROWSE_BTN, g_hFontUI);

            /* Group 2: Status */
            MakeControl(0, L"BUTTON", L"Status",
                WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                12, 76, 446, 86, hwnd, 0, g_hFontUI);

            MakeControl(0, L"STATIC", L"State:",  WS_CHILD | WS_VISIBLE, 24,  98, 46, 18, hwnd, 0, g_hFontUI);
            MakeControl(0, L"STATIC", L"Offset:", WS_CHILD | WS_VISIBLE, 24, 118, 46, 18, hwnd, 0, g_hFontUI);
            MakeControl(0, L"STATIC", L"Byte:",   WS_CHILD | WS_VISIBLE, 24, 138, 46, 18, hwnd, 0, g_hFontUI);

            g_hwndStateVal = MakeControl(0, L"STATIC", L"-",
                WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS,
                74, 98, 288, 18, hwnd, IDC_STATE_VAL, g_hFontUIBold);

            g_hwndOffsetVal = MakeControl(0, L"STATIC", L"-",
                WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS,
                74, 118, 288, 18, hwnd, IDC_OFFSET_VAL, g_hFontMono);

            g_hwndByteVal = MakeControl(0, L"STATIC", L"-",
                WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS,
                74, 138, 288, 18, hwnd, IDC_BYTE_VAL, g_hFontMono);

            g_hwndRefreshBtn = MakeControl(0, L"BUTTON", L"&Refresh",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                370, 108, 76, 25, hwnd, IDC_REFRESH_BTN, g_hFontUI);

            /* Action Buttons */
            g_hwndApplyBtn = MakeControl(0, L"BUTTON", L"&Apply Patch",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                12, 172, 112, 27, hwnd, IDC_APPLY_BTN, g_hFontUI);

            g_hwndRevertBtn = MakeControl(0, L"BUTTON", L"&Revert Patch",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                132, 172, 112, 27, hwnd, IDC_REVERT_BTN, g_hFontUI);

            g_hwndAboutBtn = MakeControl(0, L"BUTTON", L"A&bout",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                298, 172, 76, 27, hwnd, IDC_ABOUT_BTN, g_hFontUI);

            g_hwndExitBtn = MakeControl(0, L"BUTTON", L"&Close",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                382, 172, 76, 27, hwnd, IDC_EXIT_BTN, g_hFontUI);

            /* Group 3: Log */
            MakeControl(0, L"BUTTON", L"Log",
                WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                12, 208, 446, 102, hwnd, 0, g_hFontUI);

            g_hwndLogEdit = MakeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                24, 228, 422, 72, hwnd, IDC_LOG_EDIT, g_hFontMono);

            /* Native Status Bar */
            g_hwndStatusBar = CreateWindowExW(
                0, STATUSCLASSNAMEW, NULL,
                WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_STATUSBAR, g_hInst, NULL);
            if (g_hwndStatusBar) {
                int parts[2] = { CLIENT_W - 125, -1 };
                SendMessageW(g_hwndStatusBar, SB_SETPARTS, 2, (LPARAM)parts);
            }

            return 0;
        }

        case WM_SIZE:
            if (g_hwndStatusBar) {
                SendMessageW(g_hwndStatusBar, WM_SIZE, 0, 0);
            }
            return 0;

        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDC_BROWSE_BTN:
                    OnBrowseFile();
                    return 0;
                case IDC_REFRESH_BTN:
                    LogAppend(L"Refreshing status...");
                    InspectBundle(TRUE);
                    FocusDefaultAction();
                    return 0;
                case IDC_APPLY_BTN:
                    PerformPatchAction(TRUE);
                    return 0;
                case IDC_REVERT_BTN:
                    PerformPatchAction(FALSE);
                    return 0;
                case IDC_ABOUT_BTN:
                    OnAbout();
                    return 0;
                case IDC_EXIT_BTN:
                    DestroyWindow(hwnd);
                    return 0;
            }
            break;
        }

        case WM_DESTROY:
            if (g_hFontUI)     DeleteObject(g_hFontUI);
            if (g_hFontUIBold) DeleteObject(g_hFontUIBold);
            if (g_hFontMono)   DeleteObject(g_hFontMono);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* ---------------- Entry Point ---------------- */

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    (void)hPrevInstance;
    (void)lpCmdLine;

    g_hInst = hInstance;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInstance;
    wc.hIcon         = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.hIconSm       = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"SF30IntroSkipperWnd";

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"Failed to register window class.", L"Error", MB_OK | MB_ICONERROR);
        return 1;
    }

    DWORD style   = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    DWORD exStyle = WS_EX_APPWINDOW;
    RECT winRc    = { 0, 0, CLIENT_W, CLIENT_H };
    AdjustWindowRectEx(&winRc, style, FALSE, exStyle);

    int winW = winRc.right - winRc.left;
    int winH = winRc.bottom - winRc.top;

    RECT workArea;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int posX = workArea.left + ((workArea.right - workArea.left) - winW) / 2;
    int posY = workArea.top  + ((workArea.bottom - workArea.top) - winH) / 2;

    g_hwndMain = CreateWindowExW(
        exStyle,
        wc.lpszClassName,
        L"SF30th Intro Skipper",
        style,
        posX, posY, winW, winH,
        NULL, NULL, hInstance, NULL
    );

    if (!g_hwndMain) {
        MessageBoxW(NULL, L"Failed to create main window.", L"Error", MB_OK | MB_ICONERROR);
        return 1;
    }

    ShowWindow(g_hwndMain, nCmdShow);
    UpdateWindow(g_hwndMain);

    LogClear();
    if (AutoDetectBundle(g_bundlePath, sizeof(g_bundlePath) / sizeof(g_bundlePath[0]))) {
        LogAppendFmt(L"Auto-detected: %ls", g_bundlePath);
    } else {
        LogAppend(L"Could not auto-detect game folder.");
    }
    InspectBundle(TRUE);
    FocusDefaultAction();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(g_hwndMain, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    return (int)msg.wParam;
}
