# Mori desktop controls

## Settings

Run `Settings` in the command bar, use the app menu, or enter
`mori://settings`. Each window reuses its existing Settings tab. The tab
address is `chrome://mori-settings/`. Switching away hides the controls.
Escape leaves the tab open. Closing the tab uses the normal browser command.
Under **About Mori**, **All Settings** opens Chromium's full settings.

The search box filters categories by name and related terms such as
`startup`, `theme`, `sidebar`, `PiP` and `passkeys`. Narrow windows show
category icons with tooltips. New profiles have a setup shortcut on the new
tab page and a skippable introduction in General.

## Command bar

| Input | Effect |
| --- | --- |
| `>cmpct` | Find Compact Sidebar by fuzzy matching |
| `>expand sidebar` | Restore the expanded sidebar |
| `@tabs work` | Match open tabs by title, custom name, folder or URL |
| `@history example` | Query local history |
| `@spaces Studio` | Find a Space or create one named Studio |

The explicit search modes bypass network suggestions. The command bar keeps
a short in-memory list of recently run actions per window for ranking ties.
Quit requires an exact phrase.

## Sidebar and Spaces

Choose **Settings → Tabs** for Expanded, Compact or Hidden. The compact
rail has an optional expand-on-hover setting. A hidden sidebar appears at
the left edge. Double-click the sidebar divider to reset its width. Tab
previews use Chromium’s native hover cards. Ctrl+S on Linux or Command+S on macOS toggles hiding.

The layers button at the bottom of the sidebar opens Spaces. The keyboard
shortcut is Ctrl+Shift+E on Linux or Command+Shift+E on macOS. A Space is a
named browser window. Tabs, folders and favorites belong to the window.
Spaces in the same profile share cookies, history and extensions. The
switcher lists other open windows in that profile. A compositor can limit
which windows may take focus.

The tab menu labels the close action for saved tabs **Unload Saved Tab**.
Removing an item from Favorites or a folder through that menu offers a
seven-second Undo toast. Click the toast to restore it while the tab is
still open and unassigned in that window.

## Appearance

**Page edges** applies to the current window. Adaptive uses smaller margins
below 960 logical pixels and removes them below 640. Minimal removes the
page inset and radius. Rounded keeps the full inset and radius.

Choose a swatch or paste a theme code and press **Apply colors**. Use a
single color like `#477563` for a solid tint or two like `#17221D #94C5A5`
for a gradient. Copy the code to share it. These colors tint the frame and
sidebar. Light and dark appearance are controlled separately.

Named, non-private windows store local theme overrides by window name.
Windows with the same name share the override. Renaming a window changes
which override it uses. The first swatch returns to the profile theme.
Profile theme sync excludes the named window overrides.

## Linux regression check

Build Mori as described in [BUILDING.md](../BUILDING.md). The test uses the
isolated Sway harness, Playwright CLI, wtype, grim and ImageMagick. It keeps
its profile and screenshots under the ignored harness run directory.

```sh
cargo build --release --manifest-path linux/harness/vptr/Cargo.toml
linux/tests/settings_tab.sh
linux/tests/settings_tab.sh --force-dark-mode
```

The test checks tab reuse, switching, Escape, fuzzy command and tab lookup,
the Mori address, navigation, Back and closing. The native Views controls
are outside the document DOM, so the test compares the rendered page area
as well as inspecting titles and addresses through Playwright CLI.
