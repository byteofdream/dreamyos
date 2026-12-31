# Repository maintenance

## Source and generated data

Keep source, patches, package locks, licenses, documentation, tests and
wallpaper assets in the repository. Shared files under `ports/mate` support
the Cinnamon build and remain part of its dependencies. The earlier MATE
port and its test sources are retained for reference and development.

| Path | Role |
| --- | --- |
| `BUILD/boot` | Current boot image, ramdisk, kernel collection and log |
| `BUILD/graphics` | Desktop packages, extracted sysroots, headers and runtime build |
| `BUILD/coreutils` | Cached GNU tools packages |
| `BUILD/host` | Optional locally installed Linux tools, GNU-EFI and firmware |
| `BUILD/loader` | CMake loader output |
| `BUILD/ccache` | Optional compiler cache |
| `BUILD/qa` | Local validation output |
| `deps/llvm14`, `deps/toolchain`, `deps/sdk` | Extracted target dependencies |
| `deps/src`, `deps/build` | Host-tool sources and build output |
| `xnu-src` | Fetched and patched kernel tree and kernel build output |

The root `.gitignore` excludes these generated directories, downloaded
archives, installed host binaries, machine-local tool links, Python caches
and editor state. The small `xnu-loader/.gitignore` covers standalone loader
builds. Source scripts in `deps/host/bin` stay visible to Git.

Ignore rules do not remove files already tracked by Git. Review the index
when bringing an older checkout into this layout.

## Setup downloads

`deps/setup.sh` stores its downloads and generated tools in the following
locations. Paths are relative to the repository root.

| Download or output | Location |
| --- | --- |
| Theos cctools archive | `deps/iOSToolchain.tar.xz` |
| Extracted cctools | `deps/toolchain/` |
| LLVM 14.0.6 archive | `deps/clang14.tar.xz` |
| Extracted LLVM | `deps/llvm14/` |
| macOS 12.3 SDK archive | `deps/MacOSX12.3.sdk.tar.xz` |
| Extracted SDK and its generated overlay | `deps/sdk/` |
| MIG source | `deps/src/bootstrap_cmds/` |
| unifdef source | `deps/src/unifdef/` |
| tcsh source | `deps/src/tcsh/` |
| AvailabilityVersions source | `deps/src/AvailabilityVersions/` |
| libdispatch source | `deps/src/libdispatch/` |
| XNU source and kernel build output | `xnu-src/` |
| Installed host programs and tool links | `deps/host/bin/` |
| Installed MIG manual pages | `deps/host/share/` |
| Setup intermediates and logs | `deps/build/` |

The hand-maintained adapters in `deps/host/bin` remain source files. Setup
also creates an SDK overlay containing availability data, firehose headers
and `libfirehose_kernel.a`. Removing `deps/sdk` removes that overlay too.

## Full cleanup

Use [xnu-clean.sh](../xnu-clean.sh) to remove downloaded dependencies and
generated output. It works relative to its own checkout from any working
directory. Preview the plan with the first command. The second deletes
the listed paths immediately.

```sh
./xnu-clean.sh --dry-run
./xnu-clean.sh
```

**Full cleanup deletes `BUILD`, including boot images and all caches, and
the downloaded `xnu-src` tree, including local edits there.** It also removes
setup downloads, extracted tools and SDKs, installed host-tool output,
standalone loader build output and project Python bytecode. Stop builds
and QEMU sessions using these files before cleanup.

Source adapters, patches, `deps/hostinc`, `deps/iig-impl`, documentation,
licenses, port sources and package locks are preserved. The script validates
all paths before removal and refuses symlinked parent directories. A symlink
at a cleanup target is unlinked without traversing its destination.

Cleanup covers the standard locations in this checkout. Environment
overrides such as `XNU_SRC`, `XNUBOOT_WORK` and `XNUBOOT_GRAPHICS` do not add
custom locations to the removal plan. Out-of-tree caches and outputs remain
untouched. Subsequent builds require setup and dependency downloads again.

## Routine cleanup

Keep experiments in a dedicated directory selected with `XNUBOOT_WORK`.
Delete that directory when its image and logs are no longer useful. Preserve
the current boot image and dependency caches if you want to avoid rebuilding
or downloading them.

```sh
du -sh BUILD/*
rm -rf -- BUILD/runtime-test
find ports tools -type d -name __pycache__ -prune -exec rm -rf -- {} +
```

Deleting the desktop package caches requires downloads on a later build.
Deleting `BUILD/host` can remove host dependencies that are unavailable
system-wide. Deleting `xnu-src` removes local kernel edits as well as fetched
sources, so preserve such edits in `deps/patches` first.

## Keeping changes reproducible

- Put kernel modifications in an ordered patch under `deps/patches` and
  update the [catalogue](patches.md). Changes to procfs belong in
  `ports/procfs`, which the kernel build copies into the fetched tree.
- Put runtime changes in the appropriate port instead of editing a staged
  root or an extracted package.
- Record package versions and SHA-256 digests in the matching lock file.
- Keep test images separate from the default image under `BUILD/boot`.
- Preserve third-party licenses and original artwork source files.
- Check documentation links and run the relevant [tests](testing.md) after
  moving or removing files.
