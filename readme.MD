# SF30th Intro Skipper

A lightweight, reversible **Intro Skipper** mod and standalone Windows patcher for **Street Fighter 30th Anniversary Collection** (PC / Steam).

It skips the ~20+ seconds of unskippable startup logos on launch and boots straight to the Start screen by changing **1 single byte** in `Bundle\bundleMain.mbundle` — without modifying the game executable (`SF30thAnniversaryCollection.exe`).

---

## What It Skips

By default, the game's embedded `SplashScreens.plist` forces four sequential 5-second screens with skipping disabled (`dismissOnTouchEnabled: false`):

1. **Capcom Logo** (`PublisherSplashScreen` — 5s)
2. **Digital Eclipse Logo** (`DigitalEclipseSplashScreen` — 5s + audio stinger)
3. **Photosensitivity Warning** (`PhotosensitivityWarningSplashScreen` — 5s)
4. **SF 30th Anniversary Intro** (`IntroSplashScreen` — 5s)

Applying the patch empties the `splashScreens` array so the game jumps straight past all four screens.

---

## Features

- **1-byte in-place patch:** Changes a single byte in `Bundle\bundleMain.mbundle` without altering the file size or `Manifest.plist`.
- **Does not touch the `.exe`:** Leaves `SF30thAnniversaryCollection.exe` (and its signature/protection) completely untouched.
- **Auto-detection:** Automatically locates `bundleMain.mbundle` from the current folder, parent folder, Steam registry, or default Steam install paths (plus a manual **Browse...** option).
- **Signature-verified & update-resilient:** Checks a unique 26-byte pattern and nearby `"IntroSplashScreen"` context before writing, with a full-file fallback scan if a future game update shifts offsets.
- **Safe & reversible:** Blocks patching while the game is running, verifies the write afterward, and restores the exact original byte in one click.
- **Standalone:** Pure C / Win32 binary (~41 KB) with zero external runtime dependencies.

---

## Installation & Usage

### Option 1: Using the Patcher Tool (Recommended)

1. Close **Street Fighter 30th Anniversary Collection** if it is running.
2. Download or place `SF30IntroSkipper.exe` anywhere (for example, inside the game folder or an `IntroSkipper` subfolder).
3. Run `SF30IntroSkipper.exe`.
   - It will auto-detect `Bundle\bundleMain.mbundle` and display its current status (`Vanilla` or `Patched`).
   - If your Steam library is on another drive, click **Browse...** and select `Street Fighter 30th Anniversary Collection\Bundle\bundleMain.mbundle`.
4. Click **Apply Patch**.
5. Launch the game normally through Steam.

> [!NOTE]
> If Steam is installed in a restricted folder and you receive an **Access Denied** error, right-click `SF30IntroSkipper.exe` and select **Run as administrator**.

---

### Option 2: Manual Installation (No Executable Needed)

If you prefer to patch the file yourself without running `SF30IntroSkipper.exe`:

#### Using PowerShell
Close the game and run the following in PowerShell (adjust `$path` if your Steam library is elsewhere):

```powershell
$path = "C:\Program Files (x86)\Steam\steamapps\common\Street Fighter 30th Anniversary Collection\Bundle\bundleMain.mbundle"
$fs = [System.IO.File]::Open($path, 'Open', 'ReadWrite')
try {
    $fs.Position = 0x1245FF62
    $b = $fs.ReadByte()
    if ($b -eq 0xA4) {
        $fs.Position = 0x1245FF62
        $fs.WriteByte(0xA0)
        Write-Host "Patched successfully (0xA4 -> 0xA0)."
    } elseif ($b -eq 0xA0) {
        Write-Host "Already patched (0xA0)."
    } else {
        Write-Host ("Unexpected byte 0x{0:X2} at 0x1245FF62 - offset may have changed." -f $b)
    }
} finally {
    $fs.Close()
}
```

#### Using a Hex Editor (e.g., HxD)
1. Close the game and open `Bundle\bundleMain.mbundle` in a hex editor.
2. Jump to offset `1245FF62`, or search for this unique 26-byte hex pattern:
   ```text
   A4 00 00 00 09 00 00 00 0D 00 00 00 0F 00 00 00 11 D1 00 00 00 00 00 00 00 12
   ```
3. Change the first byte from `A4` to `A0`:
   ```text
   A0 00 00 00 09 00 00 00 0D 00 00 00 0F 00 00 00 11 D1 00 00 00 00 00 00 00 12
   ```
4. Save the file.

---

## How to Revert / Uninstall

You can restore the game to its exact vanilla state using any of these methods:

- **In the patcher:** Open `SF30IntroSkipper.exe` and click **Revert Patch** (restores `0xA0` -> `0xA4`).
- **Via Steam:** Right-click *Street Fighter 30th Anniversary Collection* -> **Properties** -> **Installed Files** -> **Verify integrity of game files**.
- **Manually:** Change byte `0x1245FF62` in `Bundle\bundleMain.mbundle` back from `A0` to `A4`.

---

## Technical Details

| Field | Value |
|---|---|
| Target File | `Bundle\bundleMain.mbundle` (`484,438,632` bytes) |
| Embedded Asset | `SplashScreens.plist` (offset `0x1245FDC1`, size `549` bytes) |
| Patch Offset | `0x1245FF62` (decimal `306,577,250`, `+0x1A1` inside `SplashScreens.plist`) |
| Vanilla Byte | `0xA4` — `bplist00` marker for `ARRAY(4)` (`"splashScreens": [4 items]`) |
| Patched Byte | `0xA0` — `bplist00` marker for `ARRAY(0)` (`"splashScreens": []`) |

`bundleMain.mbundle` is an uncompressed, unencrypted Digital Eclipse binary property list (`bplist00`) archive indexed by `Bundle\Manifest.plist`. Changing the array marker from `0xA4` to `0xA0` causes the `bplist00` parser to read zero splash screen entries while keeping every offset and file size intact.

---

## Building from Source

Requires **MinGW** (`gcc` and `windres`) in your `PATH`.

### Files
- `sf30_intro_skipper.c` — C / Win32 application source
- `resource.rc` / `resource.h` — Windows version info & manifest resource
- `app.manifest` — Standard Common Controls v6 manifest
- `build.bat` — Windows build script

### Build Commands
Run `build.bat`, or compile manually from the project directory:

```bat
windres resource.rc -O coff -o resource.o
gcc -Wall -Wextra -O2 -s -mwindows -static-libgcc sf30_intro_skipper.c resource.o -o SF30IntroSkipper.exe -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -ladvapi32
```

---

## Notes & Troubleshooting

- **After Steam Updates / Verify Integrity:** Verifying game files in Steam will restore the vanilla `bundleMain.mbundle`. Simply re-run `SF30IntroSkipper.exe` and click **Apply Patch**.
- **Online Play:** This mod only affects the frontend startup splash list (`SplashScreens.plist`) and does not touch arcade ROMs, emulation state, or netcode.
- **Game Running Warning:** Always close `SF30thAnniversaryCollection.exe` before patching or reverting so the bundle file is not locked.
