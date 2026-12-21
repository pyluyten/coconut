
# Coconut text editor

Use F1 for shortcuts.

* GtkSourceView text editor
* Mostly for config file & readme
* Normally ONE file at a time (uncluttered & fit for xdg-open)
* This is why it is written in C
* Open… (Ctrl+O) and dashboard favourites or recents open in a new window.
  Ctrl+click or right-click a favourite or recent file to open it in this window.
  Opened cards return to the existing document, including unsaved edits.
* Column based "tab system" so you can diff / merge / whatever
  If you want traditional distinct windows it obviously works too.
* Drag a dashboard card to another application or Coconut window to open
  the saved file. Unsaved changes stay in the original document.
* Drag a column title into another Coconut window to move the live document,
  including its undo history. Use Ctrl+Shift+N or Move to New Window from
  the filename menu to detach it. This also works for untitled documents.
* Edition
  coconut will have few "config/readme friendly" features like org-mode shortcuts
  - list navigation, switch between checkbox/not, 
  - table recognition & auto completion


# Build and run

The first prototype uses C, GTK 4.10+ and GtkSourceView 5.4+.

```sh
nix-shell -p pkg-config gtk4 gtksourceview5
make
./coconut
./coconut README.md AGENTS-LOCAL.md
make check
```

For desktop integration, run `make install` with `~/.local/bin` on your desktop session's PATH. This installs a desktop entry without changing your default editor.

## Additional syntax highlighting

Coconut loads GtkSourceView definitions from `assets/language-specs/` next
to the development binary, or from `share/coconut/language-specs/` under
the installation prefix. These definitions take priority over the default
GtkSourceView languages. KDL (`.kdl`) and Org mode (`.org`) are included.

To add a language, put its `.lang` file in `assets/language-specs/` and
restart Coconut. For an installed copy, run `make install` again first.
