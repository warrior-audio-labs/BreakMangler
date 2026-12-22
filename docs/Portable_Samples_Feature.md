# Break Mangler — Portable patch-folder samples (cross-machine)

# Portable patch-folder samples (cross-machine)

## Status
Approved design. Not built yet. Build only on explicit owner go-ahead.

## Goal
Make patch sample references portable across machines without embedding audio in the `.vcv` patch JSON.

## User-facing layout
Keep each patch in its own folder:

- `<PatchName>/` (folder)
  - `<PatchName>.vcv` (normal VCV patch file)
  - `Samples/` (folder with sample files used by that patch)

Example:
- `Jungle Breaks/Jungle Breaks.vcv`
- `Jungle Breaks/Samples/kick.wav`

Moving the whole patch folder to another Mac keeps the patch and its samples together.

## Behavior (build standard)
- No audio data is embedded in patch JSON.
- On patch save, when the patch has a known saved path (`APP->engine->getPatchPath()` non-empty), ensure a portable copy of each loaded sample exists in `<patch folder>/Samples/`.
- Copy the original sample file **byte-for-byte** (no re-encoding/conversion).
- Create `Samples/` if needed.
- If the source sample is already inside that patch's `Samples/` folder, do not copy again.
- If a different source file has the same basename as an existing destination file, use a deterministic disambiguated name (original basename + short stable hash of source path, e.g. `kick__a1b2c3.wav`). Do not overwrite a different file.
- If the same source is already copied to the expected destination, skip the copy.
- If the patch is unsaved (no patch path), skip copying and keep the absolute path.
- Copy failures (missing source, permissions, disk error) must not crash or corrupt save; keep absolute fallback.
- Never delete user sample files (Clear/Reset only clears references).

## JSON (backward compatible)
- Keep existing absolute-path field as fallback.
- Add a new relative-path field per slot (relative to patch folder, using forward slashes, e.g. `Samples/kick.wav`).
- Old patches with only absolute paths must continue to load.

## Load resolve order
For each slot:
1. If relative path is present, resolve against the current patch folder and try loading it.
2. If missing/invalid/failed, try the absolute path.
3. If both fail, keep missing/empty state but retain stored path reference(s) (do not silently discard recoverable path data).

## Safety / quality
- No audio-thread allocations/file IO in process().
- File copy/resolve only on save/load/UI load paths.
- Use `rack::system::join`, `rack::system::getDirectory`, `rack::system::createDirectory` as appropriate.
- Sanitize JSON values; ignore malformed fields.
- Cross-platform-safe path handling (forward slashes in stored relative paths).
- Keep existing patches working (absolute fallback).
- Full bug/accessibility/stability/reliability/cleanup sweeps before completion; no behavior regressions.

## Module-specific JSON fields
- Existing absolute fallback: `slots[].samplePath` (string/null)
- New relative path: `slots[].sampleRelativePath` (string/null)

## Module-specific notes (Break Mangler)
- Source file: `src/BreakMangler.cpp`.
- Current JSON: per-slot `samplePath` stored in `slots` array (`dataToJson` / `dataFromJson`).
- Add per-slot `sampleRelativePath` (string or empty/null when none) alongside `samplePath`.
- `loadSampleToSlot()` currently receives a path and stores `buf->path`; keep this, but also store/refresh relative path when appropriate (relative path is finalized on save when patch path is known).
- `dataFromJson()` currently preloads by absolute `samplePath` only. Change to resolve relative-first then absolute.
- On clear (`Clear` menu action) clear both `samplePath` and `sampleRelativePath`; do not delete files.
- On save (`dataToJson`), attempt portable copy for slots that have a loaded buffer/source path, then write both paths.
- Keep existing autosave-safe try-lock behavior in `dataToJson`; do not block/crash UI thread.
- Preserve all existing slot/pattern/bank state fields unchanged.
