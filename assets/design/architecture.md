# Architecture

The workspace is a native desktop application. [The original mockup](../../docs/file-manager.html) remains useful for visual comparison. The [requirements](../../docs/AGENTS.md) and the native application describe the current behavior, including chained folder completion during search.

## Boundaries

| Directory | Responsibility |
| --- | --- |
| [core](../../src/core) | Reusable grapheme editing, UTF-8 path operations, fuzzy scoring and file type classification |
| [app](../../src/app) | Blood pane model, navigation, application commands, configuration, automation and update loop |
| [ui](../../src/ui) | Blood input routing, layout and painting. C owns the SDL event bridge, glyph atlas, rendering primitives, native selection snapshots and worker mailboxes |
| [browse](../../src/browse) | Directory readers, notifications, asynchronous sorting, name indices and viewport metadata |
| [platform](../../src/platform) | OS adapters for paths, trash, device enumeration, MTP, app launches and safe file jobs |
| [preview](../../src/preview) | Separate workers for selected content and thumbnails. Linked FFmpeg, Poppler, Cairo, libarchive and optional librsvg |

The app runs inside the Blood `wb_main` export. The C entry point initializes SDL and owns teardown. On Unix the linker combines a Blood static library and C objects. The [Windows build](../../docs/windows.md) uses Blood's emitted LLVM IR. The ABI passes UTF-8 with explicit lengths, scalar values and two small screen-coordinate structs. C copies slices before retaining them. Blood workers invoked by the directory engine receive batches of packed names, numeric offsets and output buffers.

## Input and rendering

The SDL event loop accumulates consecutive pointer motion up to the next button, wheel or keyboard event. It keeps the latest absolute position and sums the relative movement for panning. The Blood UI skips repainting when a motion stays inside the same visual region. Adjacent drag samples still update geometry. Events, completed work and scrolling invalidate the next frame. The layout is a tree of splits whose leaves refer to independent pane records. Presets can park panes for reuse. The workspace is capped at 32 pane records.

The renderer clips to the list inset and draws only visible rows plus a small margin. Blood supplies the grapheme boundaries and cell widths shared by editing, clipping and preview wrapping. Simple text uses a shared SDL_ttf glyph atlas. PangoCairo handles contextual shaping, bidirectional runs and system fonts with a cache of up to 128 visible line textures and 16 MiB of pixels. SDL textures stay on the UI thread. The preview engine maintains a 512-slot thumbnail cache, discards outdated loads, and requests a more detailed image when zoom exceeds the fit texture. An enlarged image is clipped before texture rendering.

## Browsing and selection

A folder session has its own worker, directory reader, cancellation revision and result slot. Enumeration can publish samples at 96, 1,024 and 8,192 entries. A new query reuses the packed directory names and re-ranks them in the worker. Changing directories retires the old session without waiting on a blocked filesystem call. Natural sorting and the filename index are built off the UI thread. The browser requests metadata around the viewport, or for the whole listing when sorting by size or date.

[Nested search](../../src/browse/search.c) builds a tree index in memory. Each entry stores its own name, its parent and a 32-bit character mask, which costs 13 bytes plus the name. Up to four low-priority walkers append to it, or eight on Windows, shallow folders first. On Windows each walker lists folders through their handle in 64 KB batches with one reused buffer. Reading the NTFS master file table directly would need administrator rights, so it is not used. The ranker reads published entries without a lock. It rejects most paths by mask, assembles the rest in scratch buffers and scores them in Blood on up to eight threads. Extending a query only revisits earlier matches, and new entries are ranked once as they arrive. The best 4,096 results become ordinary rows. The index stops at 4,194,304 entries or 128 MiB of names and is freed when the search closes. A finished search sleeps until the query or viewport changes.

A selection holds a reference to its original ordering, an inclusive range and sparse name toggles. Select All avoids allocating one object per item. Copy and cut retain snapshots. A paste job constructs paths as it consumes the selection. Each transfer stages the copy, publishes without replacement, and verifies cross-volume move contents before removing source files. Jobs are serialized. Cancellation or a fault does not roll back earlier completed items.

A directory has a hard limit of 4,194,304 entries or 128 MiB of packed names. Each record holds an NFC label for sorting, filtering and highlighting, followed by the original name if its bytes differ. File operations and selection use the original bytes. Additional memory goes to metadata, indices, sorting and retained snapshots. Invalid UTF-8 names are skipped with a warning. The UI never substitutes a different valid filename for a malformed one. Copy Path limits clipboard text to 64 MiB.

## Measurements on the development machine

On Linux x86-64, KDE Wayland and the SDL OpenGL renderer, three consecutive launches reached first paint with useful rows in 199, 161 and 136 ms. The clock starts in C main and stops after SDL presentation. Dynamic loader time and physical display latency are outside this measurement. Renderer initialization dominated startup on this host. The 100 ms warm-start target remains open.

A scripted run over 100,000 disposable entries with preview and thumbnails enabled, repeated scrolling, page changes and filters measured 1.01 ms p95 from input dispatch to frame submission. A separate one-second synthetic 8,000 Hz pointer sweep originally queued over two seconds of stale motion. With coalescing and region-based invalidation the final run presented 111 frames, measured 1.55 ms p95 and reached 2.42 ms maximum queue delay. These are local measurements. Different drivers, devices and workloads can change the results.

An isolated million-entry ext4 hard-link fixture produced first rows before natural sorting finished. Final name sorting took 1.45 seconds on one run and 3.04 seconds with competing CPU load. A clean output-directory build with compiler caches populated took about 2.6 seconds. A Blood and C incremental build took 1.86 seconds. The one-second incremental target remains open. Tests used local storage, simulated phone transfers and read-only enumeration of a real KDE phone. Slow physical USB transfers and native Windows and macOS sessions remain unverified.

Nested search was measured on the same machine with a warm file cache, a 24-thread CPU and hidden files included. Ranking 459,000 entries under `/usr` took at most 9 ms per query and the walk about 140 ms. A home folder with 3.3 million entries filled the screen within 60 ms and finished walking in 2.1 to 3.6 seconds. Queries there took 34 to 90 ms from key to settled rows, and the index added about 110 MB until it was closed. Windows and macOS are unmeasured.

Use [the script protocol](../../docs/automation.md) to collect fresh `metrics` and actual pane state on the target system.

### Isolated search measurement

Blood 0.0.23 release build on this Linux x86-64 host. [Blood fuzzy](https://github.com/anomalyco/blood/tree/v0.0.23/pkg/fuzzy) selected the top 50 results from 100,000 generated filenames. One warmup followed by 21 timed runs per query. The median was 0.96 ms for `wp`, 1.11 ms for `wlp` and 6.47 ms for `ré`. The corresponding 95th percentiles were 1.10, 1.23 and 7.79 ms. This measures a matcher over short synthetic names already in RAM. It excludes enumeration, drawing, decoding, and ranking all matches.

Run `blood run --release` inside [search-bench](search-bench/) to reproduce the experiment. Times are printed in microseconds. The benchmark is isolated from the application so the dependency can be evaluated before selecting it.
