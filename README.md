
# Coconut text editor

Use F1 for shortcuts.

* GtkSourceView text editor
* Mostly for config file & readme
* Normally ONE file at a time (uncluttered & fit for xdg-open)
* This is why it is written in C
* Opening a file from the command line, Open… (Ctrl+O) or the dashboard
  brings its existing window and column to the front, keeping unsaved edits.
  New files open in the current window if it has no documents, or in a new
  window otherwise. Returning to the dashboard keeps existing documents open.
  Ctrl+click or right-click a favourite or recent file to open it in this window.
  Opened cards return to the existing document, including unsaved edits.
* Column based "tab system" so you can diff / merge / whatever
  If you want traditional distinct windows it obviously works too.
* Ctrl+W closes the current column. Closing the last column closes its window.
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


# Install the Flatpak

Install Flatpak using your distribution's package manager. In the directory
containing the downloaded bundle, run the following commands. The first
command sets up Flathub for your user so Flatpak can fetch the GNOME 51
runtime if needed.

```sh
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user --bundle ./Coconut-x86_64.flatpak
flatpak run io.github.pyluyten.Coconut
```

It is possible to open a file in flatpak'ed coconut from a terminal.
but it is a pain : 

```sh
flatpak run --file-forwarding io.github.pyluyten.Coconut @@ "$PWD/README.md" @@
```

The sandbox uses desktop portals for file access. Its settings and recent
files are stored separately from the native version under
`~/.var/app/io.github.pyluyten.Coconut/config/coconut/`.


## Build a Flatpak bundle

Install Make, Flatpak, flatpak-builder and AppStream (including
`appstreamcli compose`). Set up the Flathub remote as above. From the
repository root, install the build dependencies once and build the bundle.

```sh
flatpak install --user flathub org.gnome.Platform//51 org.gnome.Sdk//51
make flatpak
```

On NixOS with Flatpak enabled, you can run the build with
`nix-shell -p flatpak-builder appstream --run 'make flatpak'`.
The result is `dist/Coconut-<architecture>.flatpak`. Only this file needs
to be copied to another machine with the same architecture.
To install the local build on this machine, run

```sh
flatpak install --user --bundle "./dist/Coconut-$(flatpak --default-arch).flatpak"
```

## Additional syntax highlighting

Coconut loads GtkSourceView definitions from `assets/language-specs/` next
to the development binary, or from `share/coconut/language-specs/` under
the installation prefix. These definitions take priority over the default
GtkSourceView languages. KDL (`.kdl`) and Org mode (`.org`) are included.

To add a language, put its `.lang` file in `assets/language-specs/` and
restart Coconut. For an installed copy, run `make install` again first.
