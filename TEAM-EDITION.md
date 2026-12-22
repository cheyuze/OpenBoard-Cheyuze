# OpenBoard 车厘子定制版

Version 2.1.0 is based on OpenBoard 1.7.7, with Windows-focused changes for
classroom screen recording and whiteboard stability:

1. Board mode opens in a normal resizable window on Windows.
2. The existing podcast pause/resume action is exposed on the recording
   palette.
3. Podcast recordings are encoded directly as MP4 (H.264/AAC) through the
   bundled FFmpeg shared libraries. Recording uses a monotonic clock, excludes
   paused time, and checks encoding and file-writing errors. A failed recording
   keeps available temporary files; this is not a guarantee of full recovery.
4. Version 1.9.0 fixes update-download completion crashes and strengthens
   cancellation, document import, page operations, drawing previews, camera
   lifecycle handling and capture-source switching. See RELEASE_NOTES.md and
   the regression suites under tests/ for coverage and remaining limits.
5. Version 1.9.1 adds an independent website metadata/download channel, retaining
   GitHub and manual Baidu access. Stable GitHub releases are mirrored by a
   least-privilege workflow after installer hash verification.
6. Windows desktop recording leaves controls visible but excludes them from
   capture (Windows 10 build 19041+); annotations are composited separately.
   Native WASAPI loopback supports computer audio, microphone, or both with
   a shared 48 kHz stereo timeline. Physical-device coverage is not exhaustive.
7. Version 1.9.5 unifies the light native interface and line icons, redesigns
   raster-image controls, preserves content stacking during selection, and
   defaults newly inserted pictures below existing handwriting. Layer commands
   are explicit, undoable and preserved through SVG persistence.
8. A teaching-workbench link uses the default browser. Release notes appear once
   for each application version even when recurring startup hints are disabled;
   the user's checkbox preference is retained. Recording timing, capture,
   encoding and audio core were unchanged by the 1.9.5 interface release.
9. Version 1.9.6 makes the laser follow pointer movement without holding a
   button, with a continuous tapered short trail (about 140 ms and 50 logical
   pixels). Transient laser marks clear at tool, page and control boundaries,
   are not persisted as document content, and remain visible in recordings.
10. Recording controls add confirmed restart, keeping the capture area, audio,
    quality and current annotations while discarding only the current unsaved
    take. Settings expose five parallel categories with at most two menu levels.
    Desktop tools add annotation clearing; area recording keeps a dashed guide.
11. Video saving uses the Windows native file dialog. Normal desktop recording
    completion restores mouse interaction before saving; restarting retains the
    selected tool. These are recording-control changes, not a rewrite of the
    existing timing, capture, encoding or audio core.
12. Text controls and the page entry are modernized. Eraser repaint artifacts,
    handwriting undo and cursor restoration on window entry are addressed.
    PPT / PDF imports avoid redundant work while retaining slide layout.
    Tests use isolated documents, virtual input and real FFmpeg components;
    they do not replace short trial recordings with the user's physical devices.
13. Version 1.9.7 explicitly synchronizes visible board viewports after completed
    user undo/redo actions, including keyboard shortcuts and toolbar buttons.
    New stroke pushes keep their existing local-paint path. Fault-injected
    missed scene damage, rapid history operations and real client shortcut /
    synthetic tablet routing are covered; physical driver timing is not exhaustive.
14. The borderless white-canvas page mode complements 16:9 and 4:3, persists in
    SVG and page copies, and supports page-size undo/redo. Recording startup
    resolves disappeared saved audio devices to Default without enabling
    disabled audio sources; initialization failure is shown explicitly instead
    of looking like an unresponsive Record button. Capture/encoding core is unchanged.

15. Version 2.0.0 consolidates toolbar, shape and selection improvements:
    vertical overflow, pointer-anchored image paste, preset lasso/click/polygon
    shading, center-radius circles and precise two-endpoint line editing.
    A view-only pick tolerance and native hand make thin geometry selectable
    without changing its rendered width or eraser/export shape.
16. New blank documents initialize to borderless once on upgrade; later explicit
    16:9/4:3 choices and existing page formats are preserved. The release-notes
    title is “体验优化”, retaining the Yach contact and adding the requested
    teaching-training feedback form, opened in the default browser.
    Packaging does not publish a release or replace the installed application.
17. Version 2.1.0 adds a borderless canvas overview, camera inclusion in
    desktop recording, and separate organizational contacts and email in the
    startup notes. See RELEASE_NOTES.md for the controls and recovery changes.

OpenBoard remains licensed under GPLv3 with its OpenSSL linking exception; see
`LICENSE` and `COPYRIGHT`. FFmpeg is distributed separately under its own
license; the installer must include the corresponding FFmpeg license and
source-code offer appropriate for the bundled binary.
