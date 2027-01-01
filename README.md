# Gummi2027

A modified fork of the simple LaTeX editor [Gummi](https://github.com/alexandervdm/gummi) (based on upstream Gummi `0.8.3`).

> **Note:** This variant of Gummi was modified with AI/LLMs (using Google Antigravity; modification started by Ruediger Ehlers).

[![License](https://img.shields.io/github/license/alexandervdm/gummi.svg?maxAge=360000)](https://github.com/alexandervdm/gummi/blob/master/COPYING)

## Changes Over Standard Gummi (0.8.3)

### Multi-file LaTeX Support (`\input` / `\include`)
- Added **`File → Open Main File...`** (`Ctrl+Shift+O`) to recursively scan `\input{...}` and `\include{...}` directives (skipping `%` comments while respecting `\%`, deduplicating, and guarding against cycles) and automatically open all included `.tex` files in tabs.
- Launching `gummi <file.tex>` from the command line opens the main file and its included files by default.
- Highlights the main document tab label in bold when it includes other files.
- Supports automatic recompilation of **unsaved** changes across multi-file documents using shadow copies via `TEXINPUTS` and matching cache subdirectories for nested included files.
- Editing or saving any included tab compiles the main document, and switching between tabs belonging to the same document preserves the PDF preview and its zoom/crop/scroll state.

### Multi-file SyncTeX
- Forward and inverse SyncTeX (`Ctrl+Left-Click` in the PDF preview) work across multi-file documents: paths are resolved relative to the main document, the corresponding tab is switched to (or opened from disk if not yet open), the editor scrolls to the matching line, and keyboard focus moves to the editor.
- Strips `file://` URI prefixes before passing PDF paths to SyncTeX and handles variable-height pages (including cropped pages) accurately.

### Live PDF Rebuild Status & Reliable Auto-Rebuild
- Added a color-coded status indicator badge in the preview toolbar (hidden when auto-build is paused):
  - **Up to date** (green)
  - **Rebuilding** / **Rebuilding (twice)** (yellow)
  - **Error** (red)
  - **Error & rebuilding** / **Error & rebuilding twice** (yellow)
- Changes made while a compilation is already running automatically queue an immediate second rebuild when the current run finishes.
- Maintains an atomic backup of the last valid PDF and SyncTeX file so the last successfully built preview stays visible when LaTeX reports compilation errors.
- Updates rebuild status immediately on buffer edits using a thread-safe state machine and high-priority idle updates.

### Dynamic Per-Page "Crop margins" Zoom Mode
- Added a **`Crop margins`** zoom option for the PDF preview that dynamically computes each page's content bounding box after a (re)build, crops blank margins, leaves an even border on all sides, and scales each page to fit the viewport width.
- The margin size (in pixels on each side, default `32` px) is configurable in **`Preferences → Preview → Crop margins`**.
- Includes strict clipping to prevent page overlap, viewport-width cache tracking, and fixes for preserving the current page indicator and scroll position across rebuilds.

### Git Revision Diff Highlighting
- Added **`Document → Highlight Changes vs. Git Revision...`** (enabled when the active document's directory is inside a Git repository, or while a highlight is active so it can be cleared).
- Allows selecting any commit from the repository's history and highlights text **added or changed** since that commit across **all open editor tabs** (compared live against unsaved editor buffers using word-level `git diff --word-diff=porcelain`; removed text is not marked).
- Files that did not exist at the selected commit are highlighted in full; files outside the repository are left unhighlighted.
- Both foreground text color (default `#cc0000` red) and background color (default `#cccccc` light gray, 80% white / 20% black) are configurable in **`Preferences → Font & Colors → Git diff highlighting`**.

### Cache Management
- Added **`Document → Purge Cache`** to stop any running typesetter, recursively remove cached build/preview files inside `~/.cache/gummi` (preserving the directory and unlinking symlinks without following them), and clear preview state.

### UI & Usability Improvements
- Fixed PDF zoom dropdown focus handling so Up/Down arrow keys move the editor cursor instead of changing the zoom factor after choosing a zoom level.
- Rebranded user-visible name to **Gummi2027** while keeping internal identifiers (`gummi`, config/cache directories `~/.config/gummi` and `~/.cache/gummi`) compatible.
- Updated the About dialog with modification credits, precise CI build version, and commit SHA.

### Reliability, Compatibility & Packaging
- Fixed C23 / GCC 15 compatibility (explicit `(void)` prototypes for zero-argument functions) for building cleanly on Ubuntu 26.04.
- Audit fixes for thread and PID safety, `L_WARNING` handling, per-document cache isolation, `FIT_UNSET` initialization, and memory leaks.
- Added a GitHub Actions workflow (`.github/workflows/build.yml`) that builds and publishes downloadable Ubuntu 26.04 `.deb` packages (`gummi2027-ubuntu-26.04-deb`) on each push to `master`.

## Building From Source

Required Debian/Ubuntu build dependencies:

```bash
sudo apt install build-essential autoconf automake libtool pkg-config intltool \
  gettext libglib2.0-dev libgtk-3-dev libgtksourceview-3.0-dev \
  libpoppler-glib-dev libgtkspell3-3-dev libsynctex-dev zlib1g-dev
```

Build and install:

```bash
./autogen.sh && ./configure --prefix=/usr && make -j$(nproc)
sudo make install
```

Pre-built Ubuntu 26.04 `.deb` packages are available as artifacts from the [GitHub Actions](../../actions) runs.

## Upstream Project

This fork is based on [Gummi](https://github.com/alexandervdm/gummi) (`0.8.3`). See the [upstream repository](https://github.com/alexandervdm/gummi) for original documentation and history.
