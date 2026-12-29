<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/img/logo-white.svg">
    <img src="docs/img/logo.svg" alt="DockBar" width="320">
  </picture>
</p>
<p align="center">A Mac-style dock and menu bar for Windows 11.<br>Free and open source, with one shortcut to get your taskbar back.</p>
<p align="center"><a href="https://github.com/rixcy/DockBar/releases/latest/download/DockBar.exe"><b>Download DockBar.exe</b></a> &nbsp;·&nbsp; <a href="https://dockbar.rickbooth.me/">Try it in your browser</a></p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/desktop-night.webp">
  <img src="docs/img/desktop-day.webp" alt="A Windows desktop with DockBar's menu bar across the top and its dock along the bottom, with the Music icon enlarged under the pointer">
</picture>

## Install

1. Download [DockBar.exe](https://github.com/rixcy/DockBar/releases/latest/download/DockBar.exe) and open it.
2. Windows will say "Windows protected your PC", because DockBar has no paid signing certificate. If you're happy to
   trust it, choose **More info**, then **Run anyway**.
3. Choose **OK**. Your dock and menu bar appear, with the Settings window open. From then on, DockBar starts with Windows.

DockBar doesn't need admin rights. It installs to `%LOCALAPPDATA%\Programs\DockBar`. If Smart
App Control is on, Windows may block DockBar without offering a way round it.

## Get your taskbar back

Press <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>F12</kbd> to turn DockBar off, and again to turn it back on. **Turn Off DockBar**
is also in the Apple menu, at the left end of the menu bar, and in the Start menu. While it's off, DockBar has an icon by
the clock that turns it back on.

DockBar stays how you left it after a restart. If it crashes, or you end it in Task Manager, a small helper puts the
taskbar and your cursor back.

## The dock

![Icons in the dock growing as the pointer passes over them](docs/img/dock.webp)

The first time it runs, DockBar copies the apps you've pinned to the Windows taskbar.

- **Click** an app to open it, switch to it or minimise it. A dot marks the apps that are open.
- **Hover** over an app with several windows to see previews. Point at a preview to peek at the full-size window without switching apps. Move away or press **Esc** to go back. Click a preview to switch, or **×** to close that window. Scroll to see more windows if they don't all fit.
- **Drag** an app or a separator you added along the dock to reorder it, or away to remove it. Moving an open app keeps it in the dock after it closes.
- **Drop** a program or shortcut on the dock to keep it there. Drop a file on an app to open it with that app.
- **Right-click** an app for its windows, **Keep in Dock**, **Change Icon…** and **Quit**.
- **Right-click File Explorer** to open Desktop, Downloads, Documents or a folder you’ve pinned to Quick access. To add a favourite, right-click a folder in File Explorer and choose **Pin to Quick access**.
- **Drag the permanent divider beside the Recycle Bin** to resize the dock, or the empty glass at either end to move it to another side of the screen.
- **Right-click the divider** to add a separator, open **DockBar Settings…** or turn DockBar off. Right-click a separator you added to remove it.

An app's own taskbar badge, such as Discord's unread count, takes priority. An unreadable badge appears as a red dot.
Apps that were already open may send their badge only when the count changes or you restart the app.

For apps without a badge, the dock counts notifications still in **Notification Center** (Win+N), up to **99+**.
Dismiss a notification there and the count drops within a few seconds. This also works for pinned apps with no open
window. The count can differ from the number of unread messages inside the app.

If Windows asks, allow notification access to enable these counts. DockBar uses only the sending app's ID and name,
never the message text. If Windows denies access or doesn't support the listener for a standalone app, the dock
continues to show apps' own badges.

Launchpad opens the Start menu. Drop files on the Recycle Bin to delete them.

## The menu bar

<img src="docs/img/menu.webp" alt="The Edit menu open in the menu bar, with Copy highlighted" width="600">

The bold name is the app you're using. File, Edit, View and Window press its usual shortcuts for you, so **Copy** sends
Ctrl+C. If an app doesn't have a shortcut, that item does nothing there.

The DockBar icon always appears on the right. Click or right-click it for **DockBar Settings…**, **Add Separator**
and **Turn Off DockBar**.

<img src="docs/img/tray.webp" alt="The list of other apps' icons open in the menu bar, with a pin at the end of each row" width="600">

Other apps' icons, such as OneDrive and AutoHotkey, are behind the small arrow, and work as they do on the Windows
taskbar. **Click a pin** to keep that icon in the menu bar. Icons you already keep on the Windows taskbar start out
pinned, and each AutoHotkey script has its own pin.

**Right-click** an icon in the bar or the list for that app's menu. DockBar styles standard Windows menus to match
the menus on the left. Apps that draw their own menus or don't share their menu items keep their usual appearance.

If an icon is missing, restart its app. A few apps, mostly ones run as administrator, only announce their icon when they
start. **Show Windows Taskbar for 10 Seconds**, in the Apple menu, always shows them all.

The clock opens notifications, and the icons beside it open Spotlight and Quick Settings. Quick Settings and notifications
appear just below the menu bar. Scroll over the speaker to change the volume.

With several monitors, each one gets a menu bar and you choose which one has the dock.

## Spotlight

Click the magnifying glass on the menu bar, or press **Alt+Space** with [Mac Keyboard Shortcuts](#mac-keyboard-shortcuts)
on. This takes the place of the usual Alt+Space window menu. **Right-click** the magnifying glass or press **Win+S**
for Windows Search.

Start typing straight away or pick a shortcut. Use **↑** and **↓** to choose a result, **Enter** to use it and
**Esc** to go back to your app.

| Try | What it does |
| --- | --- |
| `vsc`, `notpead`, `volume` | Find Visual Studio Code, Notepad or Sound settings. Narrow a search with `app:`, `window:`, `folder:` or `settings:`. |
| `pdf budget` | Find **Budget 2026.pdf**. **Ctrl+F** limits the search to files, like `file:pdf budget`. **Ctrl+Enter** shows the item in Explorer and **Ctrl+Shift+C** copies its path. |
| `;log` | Search saved snippets by name or text. **Ctrl+E** opens the selected snippet to edit or delete it. |
| `15% of (80 + 20)` | Calculate as you type. Try `2^8` or start with `=` to stay in the calculator. |
| `? c++ string view` | Search the web in your default browser. Only **Enter** or a click sends the search. |
| `minimize` | **Minimize Others** keeps the current app's windows in place and minimises every other app. |
| `show desktop` | Show the desktop or bring your windows back, like **Win+D**. |
| `>` | Browse commands, including **Left Half**, **Right Half**, **Clipboard History**, **Emoji & Symbols** and **Take Screenshot**. |

For snippets and calculator answers, **Enter** copies the text. **Ctrl+Enter** also pastes it into the app you came from.
To save a snippet, press **Ctrl+N**, give it a name, press **Tab**, type or paste the text and press **Ctrl+Enter**.
DockBar stores snippets as plain text in your Windows user settings. Don't save passwords or API keys there.

Web searches use the browser's search engine in Chrome, Edge, Brave, Vivaldi, Chromium and Firefox. If DockBar can't
identify one of those browsers, it opens DuckDuckGo in your default browser.

DockBar searches your pins, open windows, Start menu, Store apps and common settings. It indexes up to 100,000 local
file and folder names in your user folder, including Desktop, Documents and Downloads. It skips hidden and online-only
files. It keeps the index in memory, reads no document contents and saves no search history. When you open Spotlight,
DockBar refreshes the index in the background if Windows reported a name change in a watched folder or the last scan
was more than 30 seconds ago.

## Settings

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/settings-night.webp">
  <img src="docs/img/settings-day.webp" alt="DockBar's Settings window, showing eight themes, next to a dock on the left of the screen">
</picture>

Choose **DockBar Settings…** from the DockBar icon, the Apple menu or the dock divider's right-click menu, or open DockBar again.

| Page | What you can change |
| --- | --- |
| Dock | Size, magnification, which side and display it's on, auto-hide, separators, and a lock against accidental dragging |
| Appearance | Eight themes, dock and menu bar transparency |
| Menu Bar | What it shows, and how it writes the time |
| Icons | Mac, dark, mono or original Windows icons, or your own picture for any app |
| Cursor & Keyboard | A Mac arrow in three sizes or your own cursor, and [Mac keyboard shortcuts](#mac-keyboard-shortcuts) |
| General | Update checks, starting with Windows, and a reset |

### Check for updates

In **General**, choose **Check for Updates** next to the version number. DockBar only contacts GitHub when you ask
it to check. If a newer version is available, choose **View Release on GitHub** to read the changes and download
`DockBar.exe`. Open the download to install it.

## Mac keyboard shortcuts

These are off until you turn them on in Settings, under **Cursor & Keyboard**, or choose **Mac Keyboard Shortcuts** in the
Apple menu. Alt then works like the Command key:

| Press | What it does |
| --- | --- |
| Alt+Space | Open or close [Spotlight](#spotlight) |
| Alt+C, V, X, A, Z, S, F, W, T, N, O, P, L, R, B, I, U | The same shortcut with Ctrl. In a terminal, Alt+C and Alt+V copy and paste. |
| Alt+Shift+Z, Alt+Shift+S, Alt+Shift+T | Redo, Save As, reopen a closed tab |
| Alt+Q, Alt+M, Alt+G | Quit, minimise, find next |
| Alt+Left, Right, Up, Down | Start or end of the line, top or bottom of the document |
| Alt+Backspace | Delete to the start of the line |

Alt+Tab and every other Alt shortcut stay as they are. The shortcuts don't reach programs that run as administrator. If
you share a keyboard through Deskflow, they pause while another computer has it.

## Custom cursors

Choose a cursor in Settings, under **Cursor & Keyboard**.

To use your own, select **Choose Cursor…** and open a Windows cursor (`.cur`) or animated cursor (`.ani`). DockBar keeps
a local copy. Choose **Custom Cursor** to use it again after switching styles, or **Choose Cursor…** to replace it.

**Mac Cursor**, **Large Mac Cursor** and **Extra Large Mac Cursor** change the normal arrow across Windows. Text, link and
resize pointers keep their usual shapes.

Choose **Windows Cursor** to switch back. Turning DockBar off brings your own cursor back too.

## Uninstall

Go to **Settings > Apps > Installed apps**, find DockBar and choose **Uninstall**. The taskbar comes straight back, and
DockBar's settings are deleted.

## Build it yourself

On Ubuntu, or Ubuntu in WSL:

```sh
sudo apt install g++-mingw-w64-x86-64-posix
./build.sh
```

That makes `DockBar.exe`. Run it with `--portable` to try it without installing.

The scripts in `tests` check a build. Run them on Windows, except `tests/run.sh`, which checks the Mac keyboard shortcuts
and Spotlight under Wine.

You can also run `RUNNER=wine tests/menubar.sh` and `RUNNER=wine tests/badges.sh` after building. The badge test
tries `SetOverlayIcon` first. If Wine reports success without sending the badge, the test prints a skip for API delivery
and runs the same checks with direct taskband messages. Use `--api` to require API delivery or `--messages` to test
the messages alone. Windows requires API delivery by default. The fixture supplies sample Notification Center counts
so it never needs access to your notifications. To check the listener on Windows 11, compare a toast-only app's badge
with Win+N, dismiss its notifications one at a time, then check that an app with its own badge still shows that badge.

The program is in `src`, the icon, wallpaper and fonts are in `assets`, and the website is in `docs`.

## Licence

DockBar is free to use, change and share under the [MIT licence](LICENSE). It includes the typeface
[Inter](https://github.com/rsms/inter), and its website also uses [Anek](https://github.com/EkType/Anek). Both are under
the SIL Open Font License.

DockBar isn't made by or connected with Apple or Microsoft. Apple, Mac and the Apple logo are trademarks of Apple Inc.,
and the MIT licence doesn't cover the logo. Windows is a trademark of Microsoft Corporation.
