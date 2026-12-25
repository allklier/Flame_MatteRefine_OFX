# matterefine-run: Matte Refine on the command line

The operations of the **Matte Refine** node (plugin 1) on image sequences, without Flame, for scripts and
services. It runs the plugin's own chain, so the same settings on the same pixels give the same matte. Linux
(built and tested; Rocky 9 is the release target); nothing in it is meant to be Linux-only, but a macOS build has
not been tried. Matte Refine ML is not included. `matterefine-run --help` lists every option and parameter.

## Install

The tool ships in the Matte Refine package, inside the bundle: `Contents/Resources/bin/matterefine-run`. It needs
OpenImageIO 2.5, which comes from a conda environment, not from the system. As a normal user, no sudo:

    ENV=/path/to/matterefine-env      # any folder the callers can read
    conda create -y -p "$ENV" --override-channels -c conda-forge openimageio=2.5.18
    install -m 755 MatteRefine.ofx.bundle/Contents/Resources/bin/matterefine-run "$ENV/bin/"
    "$ENV/bin/matterefine-run" --version

Call it as `$ENV/bin/matterefine-run`; the environment need not be activated. Any existing environment with
OpenImageIO 2.5 (`$ENV/lib/libOpenImageIO.so.2.5`, e.g. one that holds conda-forge's `py-openimageio` 2.5.18) can
be used instead of a new one. **After installing a newer package, copy the tool again** (`--version` and the record
name the build). To remove it, delete the file or the environment.

Why a copy in the environment: the binary looks for its libraries in `../lib` next to its own folder and nowhere
else of its own (`$ORIGIN/../lib`), which in `$ENV/bin` is the environment, wherever that is. No absolute path of
a build machine, no environment variable that a service or `ssh` might not pass on, nothing written into the
root-owned plugin folder that the next plugin install would delete. It is a DT_RPATH, so a caller's
`LD_LIBRARY_PATH` does not get in front of it, and it also finds the environment's libstdc++ (OpenImageIO needs a
newer one than Rocky 9 has). Run straight from the installed bundle, the tool stops with "error while loading
shared libraries: libOpenImageIO.so.2.5" unless an administrator links `Contents/Resources/lib` to `$ENV/lib`.

## Calls

Patterns are file paths with exactly one frame number **in the file name**: `%04d` (`%d`, `%06d`) or `####`. Only
`.exr` and `.png`. Fill Holes is on by default, as in the node; switch it off to run only something else.

    # Clean & Crush only
    matterefine-run --matte /in/matte.%04d.exr --out /out/matte.%04d.png --first 1001 --last 1040 \
      --set fill.enable=false --set clean.enable=true --set clean.crush=6

    # A chain with the picture and a Limit, unmixed RGB and a check picture
    matterefine-run --matte /in/matte.####.exr --plate /in/plate.####.exr --limit /in/roto.####.exr \
      --out /out/matte.####.exr --out-rgb /out/fg.####.exr --out-changes /out/changes.####.png \
      --first 1001 --last 1040 --picture-colour linear --set core.enable=true --set smooth.enable=true \
      --set width.enable=true --set width.matchPicture=true --set snap.enable=true --set unmix.enable=true \
      --record /out/record.json

    # Analyze Frame: print its suggestion, or use it for the run
    matterefine-run --matte /in/matte.%04d.exr --analyze 1001 > settings.json
    matterefine-run --matte /in/matte.%04d.exr --out /out/matte.%04d.exr --first 1001 --last 1040 \
      --params settings.json
    matterefine-run --matte /in/matte.%04d.exr --out /out/matte.%04d.exr --first 1001 --last 1040 \
      --analyze 1001 --analyze-apply

Settings are applied in this order, later ones win: defaults, Analyze (with `--analyze-apply`), `--params`, `--set`.
A `--params` file is `{"op.param": value, ...}`, or any JSON object with such a `"params"` object: an `--analyze`
result or the record of an earlier run. An unknown name, a wrong type or a value outside the node's range is exit 2.

## Contract

**Exit codes**

| Code | `status` | Meaning |
|---|---|---|
| 0 | `done` | every frame written (there may be warnings) |
| 1 | `failed` | cannot write (rights, full disk), out of memory, anything else |
| 2 | `usage` | wrong options or parameters; nothing was read or written; the record is on stdout only |
| 3 | `input` | a file is missing (found before the first frame), damaged, has no usable channel or another size |
| 4 | `exists` | an output or the record file exists and there is no `--overwrite`; found before the first frame |
| 5 | `interrupted` | SIGTERM, SIGINT or SIGHUP |

After 1, 3 and 5 the frames finished before the problem stay, complete; `frames` in the record names them.

**Files.** A frame is written under a temporary name (`.matterefine-<pid>-<name>`, same folder) and renamed when
complete; a signal discards the frame in work. Only `kill -9` or a crash of the machine can leave a temporary file.
An output that is also an input file is refused, even with `--overwrite` and through links. Output folders are
created. Nothing else is written or read: no home folder, no configuration file, no log.

**Processors.** All of the machine's (operations: at most 32 threads) unless `--threads N` says less; a CPU limit set by a
service manager is not seen, so pass it on.

**Stdout.** `PROGRESS frame=1001 done=1 total=40` after each finished frame; the **last line** is one JSON object: the
record (or, for `--analyze` alone, the suggestion). `--record FILE` writes the same line to a file. Warnings and errors
are also on stderr as text. A closed stdout does not stop the run. `--help` and `--version` print plain text.

**Record**

| Key | Value |
|---|---|
| `tool`, `version`, `git`, `io` | `matterefine-run`, Matte Refine's version, the build's commit, `OpenImageIO 2.5.18` |
| `status`, `exit_code`, `message` | as above; `message` is `""` for `done` |
| `inputs`, `outputs` | the patterns as given: `matte`, `plate`, `limit`; `out`, `out-rgb`, `out-changes` |
| `first`, `last` | the range asked for, or null |
| `scale`, `threads`, `picture_colour` | as used; `picture_colour` null when not given |
| `params` | all 39 parameters as used, `op.param` names |
| `analyze` | `{frame, confident, params, notes}` or null |
| `frames` | per written frame: `frame`, `width`, `height`, `matte_channel`, `pixels_changed`, `read_ms`, `refine_ms`, `write_ms` |
| `skipped_frames` | frames of the range that were **not** written |
| `empty_frames` | written frames whose matte is empty (nothing at or above 0.05) |
| `warnings` | `{frame, text}`; `frame` null when it is about the run |
| `total_ms` | wall time |

Warnings: constant input matte, empty Limit, 8-bit matte, no operation on, `unmix` without `--out-rgb`, an Analyze
without a suggestion. New keys may be added; names and meanings stay.

## Files and pixels

- **Matte channel:** `A`, else `Y` (what a grey PNG has), else the only channel. An RGB file without alpha is an error
  that lists its channels: say `--matte-channel R`, or `mean` for the mean of R, G and B. The channel used is in the
  record per frame. The matte is clamped to 0-1, NaN is 0 (as the node).
- **Limit:** `A`, else `Y`, else `R`, else the only channel. **Plate:** `R`, `G`, `B`.
- **Alpha:** RGB is used as stored, never multiplied or divided by an alpha (as the node takes the picture it is given).
- **EXR:** the display window is the frame; a smaller data window is filled with 0, overscan is cut off. The first part
  of a multi-part file is read, deep files are refused.
- **Matte output:** one channel, `Y`. PNG: 16 bit grey, rounded to the nearest 1/65535, so a 16-bit PNG matte that no
  operation changes comes back exactly. EXR: half float, ZIP, at most 2^-11 relative error.
- **RGB outputs:** `--out-rgb` is half float EXR (finite values beyond +-65504 are cut there), un-premultiplied, in the
  plate's own colour space. `--out-changes` is the node's Show Changes view.

## Differences from the node

| In Flame | Here |
|---|---|
| The host says which colour space the picture is in; Edge Colour Unmix shows an error on a non-linear one but still renders (decision 24) | Nobody can say: `unmix` needs `--picture-colour linear` and refuses otherwise (exit 2). Nothing is converted. For Snap to Image and Match Picture the option is only recorded; they take the picture as it is, as the node does |
| Pixel sizes follow the render scale (proxies) | Scale 1; for proxy files give `--scale 0.5`: the px values stay full-resolution ones |
| The matte is the source's alpha | `--matte-channel` |
| A Limit of another size: the frame passes through with a message | exit 3 |
| A constant matte or empty Limit: footer | a warning in the record |
| View | not offered; the check picture is `--out-changes` |
| Analyze Frame changes the node's settings; without a clear result it changes nothing | `--analyze-apply` for one run, `--params` and `--set` win; without a clear result a warning, and the run goes on with the other settings |
| Parameters can be animated | one value for the whole run |
| Up to 32 threads | the same; `--threads` limits operations and file reading. The result does not depend on it |

## For maintainers

- **One source:** `ofx/src/ops/refine_params.*` is the only list of parameters (node, `--help`, `--set`, record);
  `ofx/src/ops/refine_chain.*` is the only chain (parameter mapping, order, scale, Limit), called by `render()` and by
  the tool. The `op.param` names are a contract like the OFX ids: add, never rename.
- **Build:** `cmake -DMR_BUILD_CLI=ON -DOpenImageIO_ROOT=<env>` (off by default). To build, the
  environment also needs `fmt` (`conda create ... openimageio=2.5.18 fmt`: OpenImageIO's CMake files ask for it); to run
  it does not. In the build tree the bundle's
  `Resources/lib` is a link to that environment, so the tool runs in place; `package_release.sh` (now needs
  `OIIO_ENV=<env>`) removes it from the package and checks the run path and the glibc version.
- **Files:** `ofx/cli/image_io.cpp` is the only user of OpenImageIO. It encodes into memory and writes the bytes itself:
  with a full disk OpenImageIO 2.5.18's PNG writer reports success for a cut-off file (its EXR writer too, if only the
  end is lost).
- **Tests:** `refine_chain` (chain = the operations one by one, table), `refine_systest` (the node's params = the table),
  `cli_files`, `cli_plugin` (the tool's files = the plugin's render in the test host, value for value),
  `cli_contract` (exit codes, signals, record, full disk).
- **Matte Refine ML later:** `image_io`, `sequence` and `json` (the `mr_cli` library) and `Run` in `matterefine_run.cpp`
  do not depend on which chain runs, except `Run::refine()`, the parameter table and Analyze. An ML tool would be a
  second binary in its own bundle with its own table; it also needs neighbour frames and the runner process.
