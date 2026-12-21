
# Coconut text editor

Use F1 for shortcuts.

* GtkSourceView text editor
* Mostly for config file & readme
* Normally ONE file at a time (uncluttered & fit for xdg-open)
* This is why it is written in C
* Opening a file from the command line, Open… (Ctrl+O) or the dashboard
  brings its existing window and column to the front, keeping unsaved edits.
  Other files open in a new window.
  Ctrl+click or right-click a favourite or recent file to open it in this window.
  Opened cards return to the existing document, including unsaved edits.
* Column based "tab system" so you can diff / merge / whatever
  If you want traditional distinct windows it obviously works too.
* Drag a dashboard card to another application or Coconut window to open
  the saved file. Unsaved changes stay in the original document.
* Drag a column title into another Coconut window to move the live document,
  including its undo history. Use Ctrl+Shift+N or Move to New Window from
  the filename menu to detach it. This also works for untitled documents.


## Markdown and Org editing

| Context   | Shortcut         | Action                                                         |
| --------- | ---------------- | -------------------------------------------------------------- |
| Heading   | Tab              | Fold or unfold the section, including its subheadings          |
| Table     | Tab / Shift+Tab  | Align cells and move forward or backward                       |
| Table     | Alt+Left / Right | Swap the current column with its neighbour                     |
| List item | Alt+Left / Right | Cycle backward or forward through plain, unchecked and checked |


Headings start with `#` in Markdown and `*` in Org. Folding leaves saved
text intact. Search reveals a folded match.

Start a table with a pipe, for example `| Name | Value`. Tab fills missing
cells, skips separator rows and adds a row after the last cell. Markdown
tables without outer pipes need a separator row. Ctrl+Z undoes a formatting
or column change in one step.


# Build and run

Uses C, GtkSourceView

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
