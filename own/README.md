# The pill as a program of its own

The pill taskbar as a program that loads nothing into explorer.exe or ShellHost.exe, reads no symbols and downloads nothing. It shows its own pill and leaves Windows' taskbar running unseen underneath.

It ships beside the host (`ADDON_STAND_IN` in `addon/addon.conf`), which shows it only on a Windows where the injected pill cannot run, and only when Bloom starts the host with `--stand-in` (`host/standin.h`).

## How it works

- `PillBar.exe` shows one pill on every monitor and keeps the list of windows, the tray icons, progress, badges and the clock. It is set up by the add-on's own settings (`src/settings.cpp`) and starts itself anew when they change.
- Windows' taskbar rests by its own auto-hide (`src/windows_bar.cpp`). At rest nothing is done to it, so it comes back by itself however the pill ends. Only while it is out, for Start or a flashing window, it has an empty window region. What the user had set is kept on its window and put back.
- `PillGuard.exe` (`guard/main.cpp`) holds a second window with the picture of every pill, drawn already, and shows it at the moment the pill's process ends or gets stuck. Then it starts the pill again. After three ends in a row, each within a minute of its start, Windows' taskbar stays.
- The pill has a window of the class `Shell_TrayWnd` in front of Windows' own (`src/front.cpp`). Apps send tray icons, screen edges and progress to the first window of that class. The pill reads them and passes them on, so Windows' taskbar always knows the same and can take over at any time.
- A thread that works arms a named timer and puts it off when it is done (`src/deadman.h`). The guard sleeps on that timer, so a stuck pill is noticed without either program waking up while all is well.
- The first button asks Windows' taskbar for Start with the documented `SC_TASKLIST` command, and the tray icons get their messages straight from the pill.
- Names, pictures and the order of the pinned apps come from a second `PillBar.exe` that lives for a moment (`src/fetch.cpp`). UI Automation and the shell's folders would stay in memory otherwise.
- The folder, the menu of an app and the usage page are the add-on's own pages, in `PillPages.exe` (`pages/main.cpp`), which lives only while one is open.
- A pill that hides leaves the island at its edge (`src/island.cpp`).

## Build and drill

```
bash own/build.sh                      # PillBar.exe, PillGuard.exe and drill.exe in build/own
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

`PillBar.exe` refuses to start on the desktop in use unless it gets `--live`. `PillBar.exe --stop` ends it, `PillBar.exe --unveil` only gives Windows its taskbar back.

| Option | What it does |
|---|---|
| `--bloom-local <folder>` | another Bloom's local folder, with the add-on's settings in it |
| `--data <folder>` | the settings themselves, from any folder |
| `--edge left`, `top`, `right`, `bottom` | the edge of the screen |
| `--style dew`, `--light`, `--no-glass` | the looks of `common/bloom_look.h` |
| `--hide` | hides the pill at its edge, a strip of two pixels stays |
| `--pin <ids>` | the pinned apps, parted by `;`. Without it the pins and their order are read from Windows' taskbar |
| `--no-ask` | does not ask running apps to add their tray icons again |

## What it does not have yet

Media, on the pill and on the island. The island at the left or right edge, its corner places, memory and processor, and its change of shape into the pill. The folder of running apps, dragging buttons and files, managing pins. Win+1 to 9, Win+T and Win+B (the pill takes the keyboard on `kMsgFocus`, nothing sends it yet). Quick Settings, the notification center and Start stay where Windows puts them.
