# reSIDfp build patches

Local changes to the vendored reSIDfp in `lib/residfp`, kept as patches outside `lib/residfp`.

CMake copies `lib/residfp` into the build tree (`<build>/residfp-patched/<hash>/`), applies
every `*.patch` in this directory in name order and compiles that copy. `lib/residfp` itself is
not compiled or edited. The hash covers the patches and all files under `lib/residfp`, a changed
patch or a re-vendored reSIDfp gets a fresh copy on the following configure. Old copies stay in
the build tree until the build directory is cleaned.

Patch tool: `patch`, or `git apply` when `patch` is missing. Configure stops when a patch does
not apply.

## Patches

| File | What |
|---|---|
| `0001-scope-tap.patch` | Per voice output tap for oscilloscope views. `Voice::output()` caches its value, `SID::setScopeTap()` takes an int16 buffer, both `SID::clock()` variants store the three voice outputs at every sample. Off (nullptr) by default |
| `0002-extfilter-settled-start.patch` | `ExternalFilter` starts settled after reset. `reset()` clears a `primed` flag, the first `clock()` sets Vlp and Vhp to its input, so the t=0 DC step through the output highpass (start tick) is gone. No added start delay. Restoring a `State` sets it primed |
| `0003-noise-cursor.patch` | Per filter dither noise cursor, compiled only with `RESIDFP_NOISE_CURSOR` (set by `US_SOFTSID_THREADS`). Every filter of a chip model draws from one shared noise sequence, `setNoiseCursor()` gives a chip a caller owned cursor and `sharedNoiseCursor()` exposes the shared one. Lets chips clock on worker threads with the same dither as one thread. Code without define is unchanged |

## Re-vendoring reSIDfp

1. Replace `lib/residfp` with the new release.
2. Configure, a patch that no longer applies stops the configure.
3. Refresh the failing patch: copy `lib/residfp` twice (`a/`, `b/`), edit `b/`, then
   `diff -ruN a b > NNNN-name.patch` (paths `a/...` and `b/...`, applied with `-p1`).
