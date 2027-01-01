# PillTaskbar

PillTaskbar is a pill-shaped taskbar for Windows 11 that floats in the middle of the screen. It also includes taskbar folders, a usage meter, and options for icon size, auto-hide, and the system tray.

It works in two ways.

- **Standalone**, the default in the Bloom add-on. The taskbar runs as its own program, adds no code to File Explorer, and downloads no symbol files. The Windows taskbar keeps running out of sight and comes back if this one keeps stopping. See [own/README.md](own/README.md) for how it works.
- **Compatibility mode**. The `pill-taskbar.wh.cpp` mod restyles the Windows taskbar from inside File Explorer. In Bloom, choose it in Settings › Add-ons › Taskbar. Without Bloom, copy the file into Windhawk and compile it there.

This repository holds the source for both modes and the Bloom add-on. In the add-on, a small host program starts the taskbar and keeps it running.

## How compatibility mode gets symbols

The mod hooks internal functions in the taskbar DLLs, so it needs their symbol files. The first time compatibility mode turns on, the host downloads the matching Microsoft symbol files for those DLLs and caches the offsets locally. No Microsoft files are bundled in this repository or the release zip. Without an internet connection, compatibility mode cannot start for the first time. Standalone needs no symbol files.

## Build from source

You need a clang that targets `x86_64-w64-mingw32`. Either llvm-mingw or the compiler that ships with Windhawk works. You also need Python 3 and a bash shell such as Git Bash.

```
export CXX=/path/to/llvm-mingw/bin/clang++.exe   # optional, defaults to Windhawk's compiler
bash tools/build-addon.sh
```

The result lands in `build/addon`. The C++ runtime is linked in statically, so no extra DLLs ship next to the binaries.

Before you commit, run `python tools/check-public.py`. It looks for personal paths, e-mail addresses, debug symbols, and other files that must not be published.

## License

PillTaskbar is free software under the GNU General Public License, version 3 only. See `LICENSE`.

Parts of the mod come from other Windhawk mods, and the add-on bundles MinHook (BSD-2-Clause) and Zydis (MIT). Their credits and licenses are in `THIRD_PARTY.md` and `THIRD_PARTY_NOTICES.txt`.

This program comes with no warranty. Compatibility mode patches code inside explorer.exe and, to place Quick Settings next to the tray, inside ShellHost.exe. It also rewrites two animation strings in ShellExperienceHost.exe memory to turn off the notification center slide. Use it at your own risk. Windows and Windhawk are trademarks of their owners, and this project is not affiliated with Microsoft or the Windhawk authors.
