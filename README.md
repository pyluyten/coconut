
Coconut text editor

* GtkSourceView text editor
* Mostly for config file
* Normally ONE file at a time (uncluttered & fit for xdg-open)
* Settings in a hamburger menu in the CSD
* But you may go back to dashboard and open another file & another
* Ctrl-Tab ones a new ... COLUMN. See editor in column view.png mockup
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

The smoke test needs a graphical session. For desktop integration, run
`make install` with `~/.local/bin` on your desktop session's PATH.
This installs a desktop entry without changing your default editor.

## Using the prototype

- Ctrl+O opens the native file chooser. GTK selects the portal according to the desktop environment.
- Ctrl+Tab or Ctrl+N adds a blank column. Ctrl+PageUp and Ctrl+PageDown cycle through documents.
- Ctrl+S saves. Ctrl+Shift+S saves a copy and switches to it. Click the filename for file actions.
- Ctrl+W closes a saved column. Closing the window prompts before discarding unsaved changes.
- Dashboard shows open documents, starred files and the last 20 files. Settings and paths live in `$XDG_CONFIG_HOME/coconut/settings.ini` (by default `~/.config/coconut/settings.ini`).

Designed for small UTF-8 files. File reads and writes are synchronous.
List and table shortcuts are planned.
