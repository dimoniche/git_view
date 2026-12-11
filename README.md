# git_view

Minimal Git GUI for Linux (Ubuntu), focused on branch history and merge operations.
Built with **Qt 6** and the system **git** CLI.

Application version is defined in [`VERSION`](VERSION) (used by CMake, the running app, and package builds).

| Platform | Build script | Version source |
|----------|--------------|----------------|
| Linux `.deb` | `./packaging/build-deb.sh` | `VERSION` → `debian/changelog` (auto) |
| macOS `.dmg` | `./packaging/build-macos.sh` | `VERSION` → app `Info.plist` + DMG name (auto) |

To release a new version, edit `VERSION` only, then rebuild the package.

## Requirements

- CMake 3.16+
- C++17 compiler
- Qt 6 Widgets (`qt6-base-dev` on Ubuntu)
- Git 2.34+
- macOS/Linux: POSIX PTY for the built-in terminal (bundled [libvterm](https://github.com/neovim/libvterm))

### Ubuntu

```bash
sudo apt install build-essential cmake git qt6-base-dev qt6-l10n-tools
```

### macOS (Homebrew)

```bash
brew install qt@6 cmake git
cmake -B build -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
```

## Build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
./build/src/git_view
```

On macOS, pass `CMAKE_PREFIX_PATH` if Qt is not found automatically (see above).

### macOS package (.dmg)

Build a self-contained `.app` with bundled Qt libraries. Version is read from [`VERSION`](VERSION); the output is `dist/git_view-<version>-macos.dmg`.

```bash
brew install qt@6 cmake git
chmod +x packaging/build-macos.sh
./packaging/build-macos.sh
open dist/git_view-*-macos.dmg
```

Drag **git_view.app** to **Applications**. Git must be available in `PATH` (Xcode Command Line Tools or `brew install git`).

Run without installing:

```bash
open build-macos/src/git_view.app
```

## Terminal

The bottom panel is a **real interactive terminal** (PTY + VT100 emulator): you can run `git`, `vim`, `htop`, pagers, and full-screen programs. Working directory is the repository root. Press **Ctrl+`** to focus it.

## Tests

```bash
cmake -B build -DGIT_VIEW_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Create a sample repository for manual testing:

```bash
./tests/fixtures/create_fixture_repo.sh /tmp/git_view-fixture
./build/src/git_view
# File → Open repository → /tmp/git_view-fixture
```

## Command line

```bash
git_view --help
git_view /path/to/repo
git_view --repo /path/to/repo --action working-changes
git_view --action file-history --file src/main.cpp /path/to/repo
git_view --action file-diff --diff-scope staged --file README.md /path/to/repo
```

Actions: `open`, `working-changes`, `file-history`, `file-diff`, `commit`, `log`, `fetch`, `pull`, `push`.
Other options: `--repo`, `--file`, `--diff-scope`, `--lang`.

## File manager integration (Ubuntu / Nautilus)

### Debian package (recommended on Ubuntu)

```bash
sudo apt install build-essential devscripts debhelper cmake g++ qt6-base-dev
./packaging/build-deb.sh
sudo apt install ./git-view_*.deb
nautilus -q
```

The package installs:

| Component | Path |
|-----------|------|
| Application | `/usr/bin/git_view` |
| Menu entry | Applications → Development → git_view |
| Nautilus scripts | **Scripts → GitView** |
| Context menu extension | main menu (needs `python3-nautilus`, recommended) |

Recommended packages for full Nautilus menu:

```bash
sudo apt install nautilus python3-nautilus python3-gi zenity
```

Nautilus launches the same `/usr/bin/git_view` as the dock. An old path in `~/.config/git_view/integration.conf` from a previous manual install is ignored when the packaged binary is available.

### Manual install (from source tree)

TortoiseGit-style context menu for git repositories:

```bash
chmod +x integrations/install-nautilus-integration.sh
./integrations/install-nautilus-integration.sh /path/to/git_view
nautilus -q
```

- **Scripts → GitView** — works without extra packages.
- **Direct context menu items** — install `python3-nautilus`, then re-run the installer.

Configuration (manual install only): `~/.config/git_view/integration.conf` (`GIT_VIEW_BIN`). When `git_view` is installed from the Debian package, `/usr/bin/git_view` takes priority over this file.

## Features (current)

- Open local repository, list branches (local and remote) with ahead/behind counters
- Commit history with **branch graph** (lane layout) and metadata columns
- Search commit messages (Ctrl+F) across the selected branch or all branches
- Commit details panel: file list + **per-file diff** (`git show`, syntax highlighting)
- **Working tree** tab: uncommitted/staged changes (`git status`, `git diff`),
  stage/unstage per file, discard, add to `.gitignore`, built-in file editor
- **Commit** working tree changes (`git add -A` or staged only), amend, undo last commit
- Create/delete branches, checkout branch or commit, merge with conflict handling and abort
- Push, pull, fetch (with authentication help for HTTPS and SSH)
- File history and file diff windows, also available from the file manager menu
- Stash: save changes (optionally with untracked files), apply/pop/drop from **Repository → Stashes…**
- **Embedded terminal** (real PTY, see above)
- Load more commits (pagination in pages of 500)
- UI translations (Russian included); language follows the system locale

### Translations

Translation sources live in `translations/`. The `.qm` files are compiled at build
time (requires `qt6-l10n-tools` / `lrelease`) and embedded into the binary.

Language selection, in order of precedence:

1. `--lang <code>` command-line option (`auto`, `en`, `ru`):
   ```bash
   git_view --lang ru /path/to/repo
   ```
2. **View → Language** menu (Auto / English / Русский), saved in `QSettings`;
   a restart is offered immediately after the change.
3. `auto` follows the system locale (`LANG` / `LC_ALL`).

```bash
cmake --build build --target git_view_lupdate   # refresh .ts from src/
```

## Project layout

```
src/
  core/     Domain models, GraphLayout
  git/      Git CLI wrapper and parsers
  ui/       MainWindow, CommitHistoryView, CommitDetailsPanel, dialogs, terminal
tests/      Unit tests (core/, git/ and selected ui/ code)
  fixtures/ Sample repo generator
```

`src/core` and `src/git` are built as the `git_view_core` static library and shared
with the unit tests. Compiler warnings (`-Wall -Wextra -Wpedantic`) are enabled for
project code.

