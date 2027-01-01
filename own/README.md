# The pill as a program of its own

The pill taskbar as a program that loads nothing into explorer.exe or ShellHost.exe, reads no symbols and downloads nothing. It shows its own pill and leaves Windows' taskbar running unseen underneath.

The standalone taskbar is now the default in the PillTaskbar add-on. Bloom starts the host with `--serve --stand-in`. Set `taskbar.mode` to `windows` to use the older compatibility path, where the standalone bar also works as a fallback.

## How it works

- `PillBar.exe` shows one pill on every monitor and keeps the list of windows, the tray icons, progress, badges and the clock. It applies changes to the add-on's settings (`src/settings.cpp`) while running.
- PillBar uses Windows auto-hide to keep the system taskbar out of the way. It saves the current setting and window region before changing them. PillGuard and the host can restore them if PillBar stops responding or Explorer restarts. By default, it follows the existing auto-hide setting. Explicitly turning off `autohide.enabled` keeps the new bar visible.
- `PillGuard.exe` (`guard/main.cpp`) holds a second window with the picture of every pill, drawn already, and shows it at the moment the pill's process ends or gets stuck. Then it starts the pill again. After three ends in a row, each within a minute of its start, Windows' taskbar stays.
- The pill has a window of the class `Shell_TrayWnd` in front of Windows' own (`src/front.cpp`). Apps send tray icons, screen edges and progress to the first window of that class. The pill reads them and passes them on, so Windows' taskbar always knows the same and can take over at any time.
- A thread that works arms a named timer and puts it off when it is done (`../common/deadman.h`). The guard sleeps on that timer, so a stuck pill is noticed without either program waking up while all is well.
- The first button asks Windows' taskbar for Start with the documented `SC_TASKLIST` command, and the tray icons get their messages straight from the pill.
- Until the first edit, PillBar follows the pinned apps on the Windows taskbar. Pinning, unpinning, or reordering an app saves a separate list to `standalone-pins.json`. A locked, damaged or concurrently edited file is not overwritten.
- A partial view of the Windows taskbar can include running apps. PillBar can display that view but never saves it as a pin list. If Windows cannot supply the full list and no local list exists, explicitly pinning a running app starts a local list with just that app. A stalled reader is stopped after 12 seconds.
- Removing a shortcut from a folder pins it locally without changing the original shortcut. Unpinning it makes it visible in the folder again.
- The bar and the island share media controls and usage meters. The bar accepts app reordering and can reveal a running window during a file drag. The taskbar layout editor adjusts sections without changing Windows' pinned apps.
- Folders, app menus and usage details run in `PillPages.exe` (`pages/main.cpp`). One hidden helper prepares XAML ahead of a press and reads the names and icons of the folders on the bar (`pages/read_ahead.h`), which it checks against the files again when one opens. It serves one page and exits; the bar prepares its replacement after the page opens or closes.
- A pill that hides leaves the island at its edge (`src/island.cpp`).

## Build and drill

```
bash own/build.sh                      # PillBar.exe and PillGuard.exe in build/own; test copies in build/own/drill
bash own/build-pages.sh                # PillPages.exe, about a minute
bash tools/build-addon.sh own          # both, for the bundle
bash own/drill.sh <folder> 60          # everything that can go wrong, then 60 idle seconds
bash own/drill.sh <folder> soak        # 100 kills, explorer restarts and updates
bash own/drill.sh <folder> hole        # both processes killed, up to 20 ms apart
bash own/drill.sh <folder> hide        # hiding at the edge
bash own/drill.sh <folder> island      # the island of a hidden pill
bash own/drill.sh <folder> settings    # settings that change while it runs
bash own/drill.sh <folder> looks       # pictures of every look and page
bash own/drill/host.sh <folder>        # the host with --stand-in
```

The first argument is the folder for pictures. The drill makes a desktop that no monitor shows and plays Windows' taskbar and an app there, so it touches neither explorer nor the desktop in use. All drills share that desktop, so run one at a time. The exit code is the number of drills that failed.

For the isolated suite, set `OUT_DIR` to a fresh build directory and run `bash own/drill/isolated.sh`. It only builds the tests. On a separate desktop, run these commands from its `drill-test` subdirectory:

```text
drill.exe <existing-scratch-folder> all --no-launch
verify-pins.exe <new-folder-that-does-not-exist>
verify-folders.exe
verify-fetch.exe
verify-beside-clock.exe
```

The first test uses a stand-in for the shell. `verify-fetch.exe` starts copies of itself that return synthetic app records or stall mid-reply. It does not query the user's pinned apps. `verify-beside-clock.exe` checks where the small add-ons' icons go on Windows' own taskbar, with a registry key of its own in place of Windows' list.

On the active desktop, startup, `--stop`, and `--unveil` require `--live`. `--stop` asks the standalone bar to exit. `--unveil` recovers the Windows taskbar only after its owner is gone. It cannot take it away from a running bar.

| Option | What it does |
|---|---|
| `--bloom-local <folder>` | another Bloom's local folder, with the add-on's settings in it |
| `--data <folder>` | the settings themselves, from any folder |
| `--edge left`, `top`, `right`, `bottom` | the edge of the screen |
| `--style dew`, `--light`, `--no-glass` | the looks of `common/bloom_look.h` |
| `--hide` | hides the pill at its edge, a strip of two pixels stays |
| `--pin <ids>` | pinned apps separated by `;`. By default, use the local list when present, otherwise follow Windows |
| `--no-ask` | does not ask running apps to add their tray icons again |

## Limits

The standalone bar does not take over Win+1 to 9, Win+T or Win+B. Quick Settings, the notification center and Start stay where Windows puts them. Operations that would rename, move or rewrite a Windows shortcut or folder require compatibility mode.
