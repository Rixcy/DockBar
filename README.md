# DockBar

A Mac-style dock and menu bar for Windows 11. You can also switch to a Mac-style arrow while DockBar is on.

## Install
1. Unzip, then double-click `DockBar.exe` and choose OK.
2. If Windows shows "Windows protected your PC", choose **More info > Run anyway**. The warning appears because the
   program has no paid signing certificate. If Smart App Control is on, Windows may block it with no such option.

No administrator rights are needed. It installs to `%LOCALAPPDATA%\Programs\DockBar` and starts with Windows.

## Turn it off (the normal taskbar comes back)
Any one of these:
- Press **Ctrl+Alt+F12**. Press it again to turn DockBar back on.
- Apple menu > **Turn Off DockBar**.
- Start menu > **Turn off DockBar**.

It stays off after a restart until you turn it on again (click its icon by the clock).
If DockBar crashes or is closed in Task Manager, a small helper restores the taskbar and cursor.
To remove it: Settings > Apps > Installed apps > DockBar > Uninstall.

## Using it
- **Dock**: click to open, switch, or minimise. Drag to reorder. Drag up and out to remove. Right-click for windows,
  Keep in Dock, Change Icon, Add Separator and Quit. Drop a program or shortcut on it to pin it. Drag the thin divider to
  resize the dock, or the empty glass at either end to move it to another edge or screen. Right-click the divider to
  lock the dock or change its position, magnification and auto-hide.
- **Settings**: right-click the dock and choose **DockBar Settings**, or open DockBar again. Change the dock, themes and
  transparency, what the menu bar shows, and any app's icon.
- **Cursor**: right-click the thin dock divider and choose **Mac Cursor**, **Large Mac Cursor** or **Extra Large Mac Cursor**.
  This changes the normal arrow across Windows. Text, link and resize pointers keep their usual shapes.
  Choose **Windows Cursor** (the default) to switch back. Turning DockBar off restores your Windows scheme
  and remembers your choice for next time.
- **First run** copies the apps pinned to your Windows taskbar.
- **Menu bar**: File, Edit, View and Window send the usual Windows shortcuts (such as Ctrl+C) to the app in front, so an
  item does nothing in an app that lacks that shortcut.
- **Status icons** open Windows Quick Settings, Search, and Notifications. Quick Settings and Notifications appear just
  below the menu bar. Scroll over the speaker to change the volume.
- **Other apps' icons** (AutoHotkey, OneDrive and so on): click the small down arrow left of the status icons. Click,
  double-click and right-click work as they do on the Windows taskbar. Click the pin at the end of a row to keep that icon
  in the menu bar, and click it again to take it out. Pin as many as you like; each AutoHotkey script has its own pin.
  Icons you already keep on the Windows taskbar start out pinned.
- **An icon is missing?** Restart its app. A few apps, mostly ones run as administrator, only announce their icon when
  they start. Apple menu > Show Windows Taskbar for 10 Seconds always shows them all.
- With several monitors, each has a menu bar and the dock is on the main one. You can change both in Settings.

## Mac keyboard shortcuts (optional, off by default)
Apple menu > **Mac Keyboard Shortcuts** makes Alt work like the Command key while DockBar is on:

| Press | Does |
| --- | --- |
| Alt+C, V, X, A, Z, S, F, W, T, N, O, P, L, R, B, I, U | The same shortcut with Ctrl. In a terminal, Alt+C and Alt+V copy and paste. |
| Alt+Shift+Z, Alt+Shift+S, Alt+Shift+T | Redo, Save As, reopen a closed tab |
| Alt+Q, Alt+M, Alt+G | Quit, minimise, find next |
| Alt+Left, Right, Up, Down | Start or end of the line, top or bottom of the document |
| Alt+Backspace | Delete to the start of the line |

Alt+Tab and every other Alt shortcut stay as they are. The shortcuts do not reach programs that run as administrator.
If you share a keyboard through Deskflow, they pause while another computer has it.

## Building it yourself
`./build.sh` with the free MinGW-w64 compiler, then `tests/menubar.sh` to check that the menu bar logo lines up with the
words, `tests/tray.sh` to check other apps' icons on a private, invisible desktop, `tests/flyout.sh` to check that the
Windows panels open below the menu bar, and `tests/run.sh` to check the keyboard shortcuts under Wine. The Inter typeface is
included under the SIL Open Font License (`assets/Inter-LICENSE.txt`). DockBar makes no network connections.
