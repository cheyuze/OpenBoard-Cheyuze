# OpenBoard 车厘子定制版

This Windows customization of [OpenBoard](https://github.com/OpenBoard-org/OpenBoard)
focuses on classroom recording and whiteboard use. The
[initial source snapshot](https://github.com/cheyuze/OpenBoard-Cheyuze/tree/7b2b76dc152a1a87f1d1be22daa8fb1d3df8b482)
records the upstream starting point. For changes by version, see the
[release notes](RELEASE_NOTES.md) and [published releases](https://github.com/cheyuze/OpenBoard-Cheyuze/releases).

## Classroom features

1. Board mode opens in a normal resizable window on Windows.
2. The existing podcast pause/resume action is exposed on the recording
   palette.
3. Podcast recordings are encoded directly as MP4 (H.264/AAC) through the
   bundled FFmpeg shared libraries. Recording uses a monotonic clock, excludes
   paused time, and checks encoding and file-writing errors. A failed recording
   keeps available temporary files. Recovery may be incomplete.
4. The [regression suites](tests/) cover update downloads and cancellation,
   document import, page operations, drawing previews, camera lifecycle and
   capture-source switching.
5. Update checks use the website first, with GitHub as a fallback. Baidu
   downloads are handled manually. The website sync verifies the installer
   hash before publishing a stable GitHub release.
6. Windows desktop recording leaves controls visible but excludes them from
   capture (Windows 10 build 19041+). Annotations are composited separately.
   Native WASAPI loopback supports computer audio, microphone, or both with
   a shared 48 kHz stereo timeline. Physical-device coverage is not exhaustive.
7. The light interface uses line icons and dedicated image controls.
   Selection preserves stacking order. New pictures appear below existing
   handwriting. Layer changes support undo and persist in SVG files.
8. The teaching-workbench link opens in the default browser. Release notes
   appear once per application version even when recurring startup hints are
   disabled. The user's checkbox preference is retained.
9. The laser follows the pointer without a button press and leaves a short,
   tapered trail (about 140 ms and 50 logical pixels). Switching tools or
   pages clears the trail. It appears in recordings and stays out of saved
   documents.
10. Recording controls add confirmed restart, keeping the capture area, audio,
    quality and current annotations while discarding only the current unsaved
    take. Settings expose five parallel categories with at most two menu levels.
    Desktop tools can clear annotations. Area recording keeps a dashed guide.
11. Video saving uses the Windows native file dialog. Normal desktop recording
    completion restores mouse interaction before saving. Restarting keeps the
    selected tool.
12. Text controls and the page entry are modernized. Eraser repaint artifacts,
    handwriting undo and cursor restoration on window entry are addressed.
    PPT / PDF imports avoid redundant work while retaining slide layout.
    Tests use isolated documents, virtual input and real FFmpeg components.
    Make a short trial recording with the actual classroom devices before use.
13. Visible board viewports synchronize after undo and redo, including
    keyboard shortcuts and toolbar buttons.
    New stroke pushes keep their existing local-paint path. Fault-injected
    missed scene damage, rapid history operations and real client shortcut /
    synthetic tablet routing are covered. Device-specific timing can vary.
14. The borderless white-canvas page mode complements 16:9 and 4:3, persists in
    SVG and page copies, and supports page-size undo/redo. Recording startup
    resolves disappeared saved audio devices to Default without enabling
    disabled audio sources. A message explains any initialization failure.
15. The toolbar supports vertical overflow. Drawing tools support
    pointer-anchored image paste, preset lasso, click and polygon shading,
    center-radius circles and precise two-endpoint line editing.
    A view-only pick tolerance and native hand make thin geometry selectable
    without changing its rendered width or eraser/export shape.
16. New blank documents default to a borderless canvas on the first upgrade.
    Existing page formats and subsequent choices of 16:9 or 4:3 are preserved.
    The canvas overview lets users jump to a position or fit the entire page.
17. Full-screen desktop recording can include the camera preview. The startup
    notes list separate organizational contacts, email and a teaching feedback
    form that opens in the default browser.

## Version and packaging

[version.txt](version.txt) supplies the client version. Both Windows installers
read the numeric version from the packaged executable. The public installer
uses the name `OpenBoard-cheyuze-<version>-x64.exe`. The separate full installer
uses `OpenBoard-cheyuze-<version>-full-x64.exe` so the two builds can coexist.
Follow the [release guide](release_scripts/publish/README.md) to prepare one
version, build the public package, and review a draft. After stable publication
and website verification, GitHub Actions updates the README release section
and the repository's `update.json` together.

The bundled [release video](resources/library/videos/) documents an earlier
release. Its filename is part of the local URL stored in favorites. Keep
that path and the matching [catalog entry](resources/library/teaching-catalog.json)
together when updating the library.

## Licensing

OpenBoard remains licensed under GPLv3 with its OpenSSL linking exception; see
`LICENSE` and `COPYRIGHT`. FFmpeg is distributed separately under its own
license; the installer must include the corresponding FFmpeg license and
source-code offer appropriate for the bundled binary.
