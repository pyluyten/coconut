
Coconut text editor

* GtkSourceView text editor
* Mostly for config file
* Normally ONE file at a time (uncluttered & fit for xdg-open)
* Settings in a hamburger menu in the CSD
* But you may go back to dashboard and open another file & another
* Ctrl+T opens a new column. See editor in column view.png mockup
  This allows to compare / copy paste & so on
  Ctrl+PageUp/Down to navigate between tabs

   The filename is a button to "save as" "open with" or other file features.

* Dashboard
  "Favourites" are coconut favourites. Open a a file & star it .
  "Recent" are coconut recents.
  The "file" uses the xdg portal so user may also find system wide recents there.


* Edition
  coconut will have few "config/readme friendly" features like org-mode shortcuts
  - list navigation, switch between checkbox/not, 
  - table recognition & auto completion

## Build and run

The first prototype uses C, GTK 4.10+ and GtkSourceView 5.

```sh
nix-shell -p pkg-config gtk4 gtksourceview5
make
./coconut
./coconut README.md AGENTS-LOCAL.md
make check
```

For desktop integration, run `make install` with `~/.local/bin` on your desktop session's PATH. This installs a desktop entry without changing your default editor.

## Using the prototype

- The application menu offers New, Open and Keyboard Shortcuts from either view. Press F1 for the shortcut list.
- Ctrl+O opens the native file chooser. GTK selects the portal according to the desktop environment.
- Ctrl+T or Ctrl+N adds a blank column. Ctrl+PageUp and Ctrl+PageDown cycle through documents.
- Ctrl+Shift+PageUp and Ctrl+Shift+PageDown move the active column, wrapping at either end.
- Ctrl++ and Ctrl+- resize the active column. Widening a column scrolls its right edge into view.
- Ctrl+S saves. Ctrl+Shift+S saves a copy and switches to it. Click the centered filename for file actions and column sizing.
- Ctrl+D toggles a saved file’s favourite status. Ctrl+Shift+O opens the application chooser.
- Ctrl+W closes a column and asks before discarding unsaved changes. Closing the window prompts before discarding unsaved changes.
- Dashboard previews open buffers, including unsaved edits, and reads short previews of closed files in the background. Favourites appear separately from the other recent files (20 recent files tracked). Settings and paths live in `$XDG_CONFIG_HOME/coconut/settings.ini` (by default `~/.config/coconut/settings.ini`).
