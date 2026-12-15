# The twin, L1 and the renderer's mode

Written in December 2026, as they left. It says what held the engine to the renderer shape by shape, why that went, what took its place and where its code is. The engine's document is `ENGINE.md` at the repository's root; this file is history, opened when a job needs it.

## What they were

- **The twin** was a second drawing of the frame, on the CPU. Every pass wrote what it draws as a stream of SVG elements (`Pass::emit`, `twin/Twin.hpp`), placed with the shaders' own maths compiled as C++. Three things read it:
  - **L1** (`L1Test` and `L1Diff` in `:mapcorecheck`) matched it against the SVG that the renderer's Kotlin port draws at the same camera, element by element: in order for the ground, item by item for what stands up. Its 11 cases were the Westerkerk home and the Main board, in sun and in rain, and the sweeps' cameras. On the Mac, which has their data, it also matched Amsterdam's harbour, Schiphol, the Efteling, ARTIS, San Gimignano and Notting Hill.
  - **The GPU's tests** drew it with a raster of their own and held the GPU's pixels to that, and so to what the compute stages should have decided.
  - **The twin's line**, a hash of it for one fixed frame, was computed by the host build, by the phone (VK facts) and by CI's emulator.
- **The renderer's mode** (the camera state's bits 2 and 4) made the core draw as the renderer does, so that the two could be compared: only what lies within the render's radius of the view's target, without terrain, the ground, the lamps' pools and the canal names by the renderer's own rules. The app never drew in it.

## Why they went

The user dropped the match with the renderer on 16 November 2026 (`ENGINE.md`, The user's answers: "Parity is dropped"). From then on L1 held the engine to a picture it no longer has to draw, and every change to the look had to be made twice, once in the pass and once in its twin.

## What holds the engine now

| What | Held by |
|---|---|
| What the core packs and decides for a frame, on the host, the emulator and the phone | the frame's line (`frame/FrameCheck.hpp`) |
| The GPU's pixels: the glitter, the quays, the reflections, the shadows, the parks | the passes' own lists of the frame, placed on the CPU with the shaders' maths |
| The GPU's pixels: the trees, the street furniture, the items, the buildings | the records the compute stages wrote, read back and drawn on the CPU |
| What those compute stages decide | a kept value of each whole picture (`tests/gpu/captured.tsv`); the buildings' are still to come |
| The look | the engine's own references and the likeness cases, as before |

Each replacement stood beside the check it replaces, and both passed in the same run, before the old one left. A run with faults planted on purpose turned the new ones red.

## What was given up

- **Nothing compares the engine's shapes with the renderer's any more,** one by one. A shape that differs from the renderer's shows only where a reference or a likeness case looks.
- **No second model of what the compute stages decide** for the trees, the street furniture and the items. A fault there shows as a whole picture whose value moved, to be judged by eye, where the twin named the element.

## What is still there

The buildings and the ground's lines (for a park's edge) still write the twin's stream, for their own tests alone, and the ranks keep the render's radius for one view of the buildings' test. They leave once the buildings have kept values.

## Where the code is

28d2878b is the last commit with all of it: `git show 28d2878b:app/android/mapcore/cpp/twin/Twin.hpp`, the passes' emitters in the folders beside it, and L1 in `app/android/mapcorecheck/src/test/kotlin/app/atlas/mapcorecheck/twin/`.
