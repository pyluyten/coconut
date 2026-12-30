# Coconut

Coconut is a lightweight Linux text editor built with C, GTK 4 and GtkSourceView 5. Its main purpose is editing configuration files, or markdown / org-mode files like README.md. Coconut has theme, multi-cursor, multi-columns, tables edition, git history.

[Download a release](https://github.com/pyluyten/coconut/releases) · [Changelog](CHANGELOG.md) · [Packaging and releases](docs/releases.md)

![A Markdown notebook and a TOML configuration side by side in dark mode](docs/editor.png)

## Dashboard & Columns

The welcome page will show opened files, recent files, favourites. Recent & favourites are related to Coconut. It is possible to view users "system wide" favourites & recents using the "open file" dialog.

By default the various files open in columns instead of tabs. Generally user may want several windows & lets window manager display it properly, but columns may prove useful to compare or edit multiple files.

## Multi cursor

Coconut has a very light multi cursor mode, press **Ctrl+M** and use the up and down arrows to edit multiple lines.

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


![The light dashboard with previews of six favourite and recent files](docs/dashboard.png)

From a terminal, pass a relative or absolute path. Use `--new-window` to
start a separate window for a new file.

```sh
flatpak run io.github.pyluyten.Coconut README.md
flatpak run io.github.pyluyten.Coconut --new-window settings.toml
```


# Build & Install

## Install the Flatpak

Download `Coconut-x86_64.flatpak` from GitHub Releases. In the download
directory, run the following commands. Flathub supplies the GNOME 51 runtime.

```sh
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user --bundle ./Coconut-x86_64.flatpak
flatpak run io.github.pyluyten.Coconut
```

The versioned Linux tarball is for packagers targeting GNOME 51. It requires
the runtime libraries. To verify both downloads, place them beside the
release's `SHA256SUMS` and run `sha256sum --check SHA256SUMS`.

### Optional Flatpak permission

The Flatpak uses `flatpak-spawn --host` for this action. Its D-Bus permission
allows **arbitrary host commands** as your user, so the manifest leaves it
disabled. To allow it, close Coconut and run

```sh
flatpak override --user --talk-name=org.freedesktop.Flatpak io.github.pyluyten.Coconut
```

To disable it again, close Coconut and run

```sh
flatpak override --user --no-talk-name=org.freedesktop.Flatpak io.github.pyluyten.Coconut
```

## File access and permissions

The Flatpak requests **read and write access to host files** with your user
permissions. This includes files outside the projects you open. It preserves
ordinary project paths when opening from the terminal or desktop, and lets
the dashboard reopen files by path. Flatpak reserves some paths, including
`/etc` and `/usr`. Their host equivalents are `/run/host/etc` and `/run/host/usr`.

With the GVfs admin backend, choose **Open as Administrator…** and enter
an absolute host path, or pass a URI such as `admin:///etc/hosts` from the
terminal. GVfs may ask you to authenticate. Coconut itself runs as your user.

The dashboard stores file locations and preferences under
`~/.var/app/io.github.pyluyten.Coconut/config/coconut/`. For a narrower
file grant, close Coconut first and launch it with the document portal.
Files shared this way may appear under `/run/user/…/doc/`.

```sh
flatpak run --nofilesystem=host --file-forwarding io.github.pyluyten.Coconut @@ "$PWD/README.md" @@
```

See the [permission rationale](docs/releases.md#permissions) for the full list.


## Build from source

Install Make, a C compiler, pkg-config, GTK 4.10 or later and GtkSourceView 5
development files. Native builds need Git on PATH for history and the test suite.
The Flatpak includes its own Git executable. Run `make` and `./coconut`. Run `make check` in a graphical
session. On NixOS you can use the following shell.

```sh
nix-shell -p pkg-config gtk4 gtksourceview5 git
make
make check
```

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
