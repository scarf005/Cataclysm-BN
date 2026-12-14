# Fork builds on Linux

Use [Fork portable builds](../../.github/workflows/fork-portable.yml) on
`scarf005/Cataclysm-BN`. The workflow builds the current `ci/fork-portable` commit.
To test game changes, include them on that branch. The `review` layout takes two explicit commits.

```sh
gh workflow run 452897607 -R scarf005/Cataclysm-BN --ref ci/fork-portable -f layout=one
gh run list -R scarf005/Cataclysm-BN --workflow 452897607 --branch ci/fork-portable
gh run download RUN_ID -R scarf005/Cataclysm-BN -p 'portable-*' -D packages
```

| Layout   | Runners                | What it checks                                                           |
| -------- | ---------------------- | ------------------------------------------------------------------------ |
| `one`    | Ubuntu                 | Builds Linux x64, Windows x64, macOS arm64 and Android arm64 in sequence |
| `two`    | Ubuntu, macOS          | Uses the native macOS build and DMG packaging                            |
| `three`  | Ubuntu, macOS, Windows | Adds native MSVC, Linux and Windows tests, formatting and data checks    |
| `cross`  | Ubuntu                 | Compiles selected Windows and macOS source files and uploads both logs   |
| `review` | Ubuntu                 | Runs one failing test and its fix in the same build directory            |

Each target requires its own compilation. The Linux job shares its generated shaders with
the native jobs. These start after the Linux job finishes. For releases, use
the [release workflow](../../.github/workflows/build.yml).

For `one`, run `sha256sum -c SHA256SUMS` inside the downloaded artifact directory.
Check the job result as well. A failed job can upload partial results.
The Windows ZIP contains LLVM-MinGW and SDL runtimes. The macOS ZIP contains a
`.app` built with the [OSXCross Open SDK](https://github.com/tpoechtrager/osxcross-open-sdk)
and SDL frameworks. Preserve symlinks when extracting it. The APK uses the PR debug key.
The Linux runner checks the Linux executable and the foreign packages. Run each foreign
package on its target OS to check startup, graphics, input and sound.

## Check a regression

Use two full commit IDs accessible from the public fork. Both revisions must contain
the same named test. The controller checks the Catch2 XML for failing assertions on
red and passing assertions on green. A crash or empty selection fails the job.

```sh
gh workflow run 452897607 -R scarf005/Cataclysm-BN --ref ci/fork-portable \
  -f layout=review -f red=RED_SHA -f green=GREEN_SHA -f test=EXACT_CASE_NAME
```

Builds on the stable experiment branch can reuse compiler cache entries across runs.
Review jobs restore the cache and keep their new objects local to the job.

## Test Cosmopolitan separately

From the repository root on Linux x64, run `bash build-scripts/portable/cosmo.sh`.
It downloads pinned tools, patches a private SDL source tree, and builds a C++23
program that draws into a software surface and checks the pixel value. Install
`qemu-aarch64-static` to run the arm64 code in the same executable. The experiment
covers the SDL software renderer. The four game packages use platform toolchains.
