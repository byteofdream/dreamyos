# DriverKit `iig` stand-in

`iig` is Apple's **closed-source** DriverKit interface generator. During a normal
XNU build it takes every `iokit/DriverKit/<Class>.iig` and writes two files:

| output                | contents                                                              |
| --------------------- | --------------------------------------------------------------------- |
| `<Class>.h`           | the class/interface declarations                                      |
| `<Class>.iig.cpp`     | the RPC glue: the `OSMetaClass` definition, `Dispatch`, and the marshalling wrappers that turn a userspace `DriverKit` call into an in-kernel `..._Impl` call |

`deps/host/bin/iig` replaces the tool: for the header half it copies the
**pre-generated kernel-flavour** header that the macOS SDK ships in
`Kernel.framework/Headers/DriverKit/`; for the `.cpp` half it copies
`deps/iig-impl/<Class>.iig.cpp` if one exists here, otherwise it writes an empty
placeholder.

Without any `.iig.cpp` the kernel link fails with ~50 undefined symbols, all of
them DriverKit RPC entry points. `OSObject.iig.cpp` (this directory, generated)
supplies them so the kernel links:

* **9** `OSDefineMetaClassAnd{Abstract,}Structors` definitions for the classes
  whose metaclass only existed in the missing `iig` output;
* **20** wrappers for generated methods whose `..._Impl` the kernel really
  implements — a tail jump, which is argument-compatible because the wrapper and
  the `_Impl` differ by one trailing argument;
* **43** stubs returning `kIOReturnUnsupported` for the methods that only make
  sense with a userspace DriverKit driver present;
* `__llvm_profile_get/write_buffer_internal` no-ops (PGO bookkeeping that
  `OSKext.cpp` references but no profile runtime provides here).

## Consequence

The kernel **links, loads and runs**. In-kernel callers of the DriverKit methods
keep working by reaching the `_Impl` implementations. What does **not** work is
an actual user-space DriverKit driver: its RPC reaches the `kIOReturnUnsupported`
stubs. That is fine for "compile XNU on Linux"; it is not a usable DriverKit host.

## Regenerating

The file is checked in because regeneration needs a failed link; it is only
needed if the kernel ever grows new undefined DriverKit symbols. To redo it:

1. Empty the stand-in so the link breaks:

   ```bash
   : > deps/iig-impl/OSObject.iig.cpp
   ```

   and force the `iokit/DriverKit` objects to regenerate (delete **both**
   `<Class>.h` and `<Class>.iig.cpp` for the affected classes):

   ```bash
   rm -f xnu-src/BUILD/obj/DEVELOPMENT_X86_64/iokit/DriverKit/*.h \
         xnu-src/BUILD/obj/DEVELOPMENT_X86_64/iokit/DriverKit/*.iig.cpp
   ```

2. Build and capture the link's undefined symbols (the `__ZN...` ones), one per
   line, into `undefined.txt`.

3. Capture the symbols the kernel *does* define, one per line, into
   `defined.txt`:

   ```bash
   find xnu-src/BUILD/obj/DEVELOPMENT_X86_64 -name '*.o' -o -name '*.cpo' \
     | xargs deps/llvm14/bin/llvm-nm --defined-only -g > defined.txt
   ```

4. Regenerate:

   ```bash
   deps/gen-iig-stubs.py undefined.txt defined.txt deps/iig-impl/OSObject.iig.cpp
   ```

`deps/gen-iig-stubs.py` has the full explanation of what each part of the output
means. (The adaption from HakiOS's arm64 script is only the tail-jump encoding:
x86_64 `jmp` instead of arm64 `b`.)
