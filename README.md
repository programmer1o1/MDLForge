# MDLForge

Standalone, cross-platform build of `studiomdl` with minimal runtime dependencies.

## Build

### Windows

Requirements: CMake 3.16+ and Visual Studio.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

Output: `build/utils/studiomdl/Release/studiomdl.exe`

Defaults to **32-bit** (`STUDIOMDL_REQUIRE_32BIT=ON`) on Windows. Pass `-DSTUDIOMDL_REQUIRE_32BIT=OFF` and `-A x64` for a 64-bit build — output is fully compatible with Source engines either way.

`-DSTUDIOMDL_MSVC_STATIC_RUNTIME=ON` links the MSVC runtime statically for redistribution.

### Linux / macOS

Requirements: CMake 3.16+ and a C++17 compiler toolchain.

```sh
cmake -S . -B build -DSTUDIOMDL_REQUIRE_32BIT=OFF
cmake --build build
```

64-bit builds produce on-disk MDL/VVD/VTX/PHY files that match Source's 32-bit layout exactly — pointer fields in the on-disk structs are pinned to 32 bits regardless of host bitness, so a 64-bit `studiomdl` on Linux or macOS produces files the (32-bit) Source engine loads correctly.

On Apple Silicon Macs this builds a native arm64 `studiomdl`; Rosetta is not needed. For one binary that runs natively on both Apple Silicon and Intel Macs, add:

```sh
-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
```

Mac builds target macOS 11.0 and later. Pass `-DCMAKE_OSX_DEPLOYMENT_TARGET=<version>` to change that.

The arm64 and x86_64 compilers write byte-identical models. That relies on three things: nothing that reaches a model uses the approximate `rsqrtss`/`rcpss` instructions, which differ from CPU to CPU, fused multiply-add is turned off (`-ffp-contract=off`), and trigonometry goes through the `double` functions, because Apple's `float` ones differ between CPUs.

### CI

CI build scripts live in `.ci/` and are used by `.github/workflows/ci.yml`:

- Windows: `.ci/build.ps1`
- Linux/macOS: `.ci/build.sh`

## Install

```powershell
cmake --install build --config Release --prefix <install-dir>
```

For single-config generators (Ninja/Makefiles), omit `--config`.

## Run

```text
studiomdl <path/to/model.qc> -game <path/to/moddir>
```

`-game` must point to the directory that contains `gameinfo.txt`.

Useful flags (in addition to stock `studiomdl` options):

- `-nosw` — skip writing `.sw.vtx` (software-renderer LOD, unused by modern Source games)
- `-noxbox` — skip writing `.xbox.vtx` (original Xbox LOD)

## Notes

### vphysics (collision compilation)

`$collisionjoints`/`$collisionmodel` compilation requires an `IPhysicsCollision` / `IPhysicsSurfaceProps` implementation loadable at runtime. MDLForge ships a bundled module under `vendor/vphysics/` that builds on all three platforms and is placed next to the `studiomdl` binary so the loader finds it automatically.

**Origin and licensing.** The implementation is MIT-licensed. Most of it (format structures, volume / centroid / inertia math, axis remap, ledge layout, half-edge graph construction) was developed clean-room from public IVP format documentation and Valve's public SDK headers. The specific convention for IVP's `compact_edge.opposite_index` field — a signed offset in 4-byte slot units, *not* a linear edge index — was derived by reading `nillerusr/source-engine`'s vphysics tree as a format reference; the code here is original but the bit-level format choice was confirmed against that reference. All collision logic, ray-casts, and data flow are our own code.

The bundled module:

- Is enabled by default via `-DMDLFORGE_BUILD_VPHYSICS=ON`. Set `OFF` to skip it if you want to provide your own `libvphysics.{so,dylib,dll}`.
- Produces `.phy` files that match Valve's stock output field-by-field on well-authored physics meshes. Validated against shipped reference models — per-solid `massCenter`, `upperLimitRadius`, ledgetree node bounds, and compact-surface/ledge layout all agree to four decimals. Ragdolls collide and settle normally in Source engines.
- Implements the IVP wire format correctly: inches→meters scaling, Source→IVP axis remap (`(x,y,z)→(x,-z,y)`, a +90° rotation about X), 16-byte-aligned ledge layout (ledges before tree nodes), volume-weighted centroid via tetrahedral decomposition, rotation inertia about the solid's center of mass, half-edge adjacency with signed-slot `opposite_index`, and ray-cast `pierce_index` for penetration-depth queries.
- Writes rotation inertia the way Valve's files do: `sqrt(y² + z²)` per axis from the solid's second moments, not the textbook `y + z`. Recomputing 25 shipped solids from their own hulls matches 21 to within 0.1%; the other four are off by 1–15%.
- Uses [akuukka/quickhull](https://github.com/akuukka/quickhull) (public domain) for convex hull construction.

The loader (`utils/common/physdll.cpp`) probes per-OS filenames:

- Windows: `vphysics.dll`
- Linux: `libvphysics.so`, `vphysics.so`
- macOS: `libvphysics.dylib`, `vphysics.dylib`

Search order: `<exe_dir>/` → `<exe_dir>/bin/` → bare filename (standard loader paths) → `<gamedir>/bin/` → `<gameroot>/bin/`. The exe-dir probe (resolved via `_NSGetExecutablePath` on macOS, `/proc/self/exe` on Linux) is what makes co-located `libvphysics.*` work without setting `LD_LIBRARY_PATH` / `DYLD_LIBRARY_PATH`. To use a user-supplied vphysics instead of the bundled one, drop it into any of those locations — the first found wins.

### Tests

With the vphysics module enabled, CTest targets are registered:

```sh
ctest --test-dir build --output-on-failure
```

Runs four phase tests:
- `phase4a_smoke` — dlopen + `CreateInterface` factory
- `phase4b_convex` — `ConvexFromVerts` against analytical cube / tetrahedron
- `phase4d_serialize` — round-trip `.phy` structure
- `phase4e_surfaceprops` — KV1 surfaceproperties parser

Disable with `-DMDLFORGE_VPHYSICS_TESTS=OFF`.

Eight end-to-end tests generate a model, compile it with the built `studiomdl` and check the files it writes:
- `e2e_large_mesh` — a single 33,000-vertex mesh keeps every vertex and triangle
- `e2e_limitrotation` — `$limitrotation` uses the sequences it names and rejects unknown ones
- `e2e_maxverts` — `$maxverts` splits only what is over the limit, keeping geometry, shading and body group numbers
- `e2e_materials` — 128 materials on one model, a skin that swaps 40 of them, and clear errors past the limits
- `e2e_weightlist` — `$weightlist` and `$defaultweightlist` naming all 120 bones of a skeleton
- `e2e_total_verts` — a 224,000-vertex model, past the size of the old fixed output buffers
- `e2e_inertia` — `.phy` mass center, inertia and surface deviation against closed-form values (needs the vphysics module)
- `e2e_same_bytes` — the arm64 and x86_64 halves of a universal Mac build write identical files (universal builds only)

Disable with `-DMDLFORGE_E2E_TESTS=OFF`.

A `.phy` dumper lives at `vendor/vphysics/tools/phy_dump.cpp` for inspecting any `.phy` file's structure — useful when diagnosing model loading issues in-game.

## studiomdl changes

- **`$jigglebone`** — physics jiggle bones, same QC syntax and defaults as the Source SDK 2013
  studiomdl: `is_flexible`, `is_rigid`, `has_base_spring` and `is_boing` blocks (`length`,
  `tip_mass`, `pitch_/yaw_/along_stiffness` and `_damping`, `angle_constraint`, `yaw_constraint`,
  `pitch_constraint`, `allow_length_flex`, `base_mass`, `left_/up_/forward_constraint`, …).
  Written as `mstudiojigglebone_t` (`STUDIO_PROC_JIGGLE`, `BONE_ALWAYS_PROCEDURAL`). Works with
  `$include`, so a model can keep its jiggle rules in a separate `.qci`.
- **Models over 32,767 vertices** — the LOD vertex reorder (`write.cpp`) kept each mesh's map into
  the flattened vertex list as `short`, so every vertex past 32,767 got a wrapped index and the
  VTX referenced garbage. Meshes after that point rendered as nothing in game. The map is now
  `int`, and it's built in one pass instead of an O(n²) scan.
- **Single meshes over 32,767 vertices** — the VTX field `origMeshVertID` was a signed `short`, so one
  mesh past that size crashed or aborted. It is now `unsigned short` (same file layout), which allows up
  to the 65,536 vertices a source file can hold.
- **`$maxverts <limit> [clamp]`** — models with more than `limit` vertices are split into models of at
  most `clamp` vertices (default: same as `limit`); both are held to 1,024–65,536. The extra parts go
  into always-visible body parts at the end, so the QC's own body groups keep their numbers. A model
  that can't be split safely (a choice in a `$bodygroup`, eyeballs, flexes, or an LOD replacement) is
  an error that says why. Without the command nothing is split.
- **128 materials per model** — `MAXSTUDIOSKINS` raised from 32. `$texturegroup` can swap as many, and
  now reports too many skins or materials instead of writing past its table.
- **128 bones per `$weightlist`** — up from 16, so a list can name every bone a model can have.
- **No fixed limit on total vertices** — the `.vvd` and `.vtx` were built in fixed 8 MB and 4 MB
  buffers, so a model past about 131,000 vertices crashed. Output buffers are now sized to the model.
  An `.mdl` over 8 MB, usually from animation data, stops with an error instead of crashing;
  `$animblocksize` moves that data to an `.ani`.
- **`$limitrotation` with sequence names** — `$limitrotation "bone" "seq1" "seq2"` crashed. The names
  now work: only those sequences decide the bone's alignment. An unknown name is an error.
- **Fast SMD loading** — vertex unification (`lookup_index`) uses a hash on (material, position,
  texcoord) instead of a linear scan over every vertex so far. The output is identical, and a
  65k-triangle SMD compiles in under 2 minutes instead of about 13.
- **More source triangles** — `MAXSTUDIOTRIANGLES` raised from 65,536 to 262,144. The SMD loader
  kept faces in fixed arrays of that size and silently overran them (memory corruption, crash
  later), and it now stops with a clear error if a model ever exceeds the limit. The engine's real
  limits (per-mesh vertices/indices, 53 bones per strip) are unaffected.
- **`MDLFORGE_DEBUG_MESHES=1`** — prints each source mesh's vertex and face ranges and flags any
  face index outside its mesh.
