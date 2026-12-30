# Releasing Coconut

## Build and verify

Both packages include the GNOME SDK Git executable under `libexec/coconut/`
and its licenses under `share/licenses/git/`. History uses Git's built-in
commands inside the sandbox and requires no host command permission.

Use the [Flatpak build prerequisites](../README.md#build-a-flatpak-bundle)
and install GNU tar, gzip and sha256sum. From the repository root, run
`make release`. On NixOS use the following command.

```sh
nix-shell -p flatpak-builder appstream --run 'make release'
```

The target builds the Flatpak once, archives the installed program and its
resources from `dist/build/files`, then creates and checks `dist/SHA256SUMS`.
The archive excludes build metadata, debug symbols and the SDK. It uses
the binary compiled in the GNOME SDK, avoiding a dependency on the build
machine's Nix store. Keep the tarball layout intact so the binary finds
`../share/coconut/language-specs`.

## Publish on GitHub

1. Put the newest release first in the [AppStream metadata](../packaging/io.github.pyluyten.Coconut.metainfo.xml).
   Its version drives the About window, `--version`, archive name and tag check.
   Update the release date and add a matching heading to [CHANGELOG.md](../CHANGELOG.md).
2. Run `make check` and `make release`. Review the changes, commit them and
   push the release commit to GitHub. Include the workflow and both screenshots.
3. When ready to publish, run the commands below from the release commit.
   Pushing the tag starts [the workflow](../.github/workflows/release.yml).
   It checks the version, runs the GTK tests, builds the x86-64 artifacts
   and publishes a public GitHub Release using the changelog entry.

```sh
set -e
version=$(make -s version)
make -s release-notes TAG="v$version"
git tag -a "v$version" -m "Coconut $version"
git push origin "v$version"
```

GitHub Actions must be enabled and permitted to publish releases. Check
the run and confirm that all three assets are available without signing in.

## FlatPark submission

After publication, open an [issue with FlatPark](https://github.com/flatpark/flatpark/issues/new).
See [their developer guide](https://flatpark.org/docs/developers/your-app/).
The following draft assumes the first published release is v0.3.2. Replace the
version if necessary and include the archive checksum from the published release.

> I maintain Coconut and would like it listed on FlatPark. I approve this listing.
> Coconut is a GTK 4 text editor for configuration files and notes.
> Its app ID is `io.github.pyluyten.Coconut`. It uses GNOME 51 and GtkSourceView 5.
> The x86-64 archive contains `bin/coconut`, desktop integration, syntax definitions
> and licence files. Please preserve the directory layout.
>
> - [Project and screenshots](https://github.com/pyluyten/coconut)
> - [Linux archive](https://github.com/pyluyten/coconut/releases/download/v0.3.2/coconut-0.3.2-linux-x86_64.tar.gz)
> - [SHA-256 checksums](https://github.com/pyluyten/coconut/releases/download/v0.3.2/SHA256SUMS)
> - [Permission rationale](https://github.com/pyluyten/coconut/blob/v0.3.2/docs/releases.md#permissions)

## Permissions

| Manifest permission | Purpose and scope |
| --- | --- |
| `--socket=wayland`, `--socket=fallback-x11` | Display GTK windows on Wayland or fall back to X11. |
| `--share=ipc` | Share memory for X11 rendering. |
| `--device=dri` | Let GTK use hardware-accelerated rendering. |
| `--filesystem=host` | Open and save configuration files across projects and mounted drives using their host paths. A direct terminal invocation can pass a relative path. Portal-only access can replace paths with document IDs, making same-named files difficult to distinguish. This broad grant allows reading and writing unrelated files within the user's permissions. |
| `--talk-name=org.gtk.vfs.*`, `--filesystem=xdg-run/gvfsd` | Contact host GVfs services and their sockets. This enables access to GVfs mounts, including the admin backend when installed. Administrative actions are subject to host authorization. |

The manifest does not request direct network access or permission to launch
arbitrary host commands. GVfs services can still access remote mounts.
FlatPark reviews broad permissions individually. Include the rationale in
the submission and discuss narrower alternatives with its maintainers.
