---
name: dcc-cpm-z80
description: 'Write, build, test, and debug dcc C applications for Z80 CP/M. Use the Altair interactive CP/M emulator in the Apple container for application runtime tests, including VT100 console and DXSVC behavior. Covers the 16-bit target, dccmake, DCCRTL, and project disk images.'
argument-hint: 'Describe the C CP/M-Z80 task (write, build, test or debug)'
---

# dcc C for CP/M 2.2 / Z80

dcc is a cross-compiler (runs on the host) that emits Z80 assembly for CP/M 2.2.
The runtime is [DCCRTL.MAC](DCCRTL.MAC); programs run on real hardware or in
the shared Z80 CP/M Apple container.

**Assume standard C89 plus dcc's first-class `_Bool` scalar type and
target-appropriate C99/C11 front-end compatibility.** dcc is not a hosted
desktop C implementation: the CP/M 2.2 runtime, Z80 data model, and DCCRTL
library subset are part of the compiler contract. Anything not listed here
should be treated as ordinary C89/C99/C11, but CP/M/Z80 limits always win over
host ABI expectations.

## Compiler conformance level

- C89 is the baseline language, except where the Z80 data model makes a hosted
  assumption impossible (`double`, `long long`, host-sized `int`, and host ABI
  macros are not part of the target contract).
- Target-appropriate C99/C11 front-end compatibility is supported when tested and
  documented below.
- Not-yet-implemented C99/C11/GNU front-end features are candidates for future
  support, not permanent target exclusions.
- True target/runtime exceptions are: `double`/`long double`, `long long`/64-bit
  integers, host ABI assumptions, host-sized integer expectations, hosted
  byte-stream stdio behavior, wide-character Unicode runtime behavior, POSIX,
  locale, signal, time, threads, and atomics.

## When to use

- Writing, porting, or reviewing C89/C99/C11 code compiled by `dcc`.
- Building with `dccmake`, testing in the Altair interactive CP/M emulator,
  or debugging in the Apple container.
- Using the repository's ROMLESS-SVC client (`Apps/COMMON/DXSVC.H` / `DXSVC.C`).
- CP/M file I/O, VT100/ANSI console UIs, or DCCRTL work.

## Shared DXSVC service and timer helpers

For applications in this repository, read
[DXSVC.H](../../../Apps/COMMON/DXSVC.H) before issuing hardware or host-service
I/O. Add `../../COMMON/DXSVC.C` to the app's `dccmake.txt` inputs when using
these helpers, and include the header from the C source. This provides the
shared ROMLESS-SVC transport without each app reimplementing command framing,
response polling, error draining, and channel reset.

- Prefer `svc_operation_send(group, operation, payload, payload_length,
  response, response_capacity)` for one operation with a small payload, or
  `svc_call_service` for an already assembled request. Check for a negative
  return; generic calls report transport/service errors and reset the channel.
- Use `svc_start_timer(id, milliseconds)` and `svc_timer_active(id)` for
  millisecond delays (timer IDs 0–2). Polling these dedicated timers does not
  occupy the shared service channel, so an app can check `kbhit()` while it
  waits and handle Escape/Ctrl+C responsively. Timer helper errors are fatal.
- Use `svc_access_stopwatch` when elapsed time is needed. Decode its four-byte
  result as an unsigned little-endian 32-bit count.
- The generic client can encode any operation number; that does not mean a
  firmware or emulator backend implements it. Check the corresponding service
  dispatcher before using an operation. For example, the BLINK.BAS
  utility operation 4 is not implemented by the current utility service.

Do not duplicate the DXSVC inline-assembly transport or poll service status
ports directly when a matching helper exists. Use direct `inp`/`outp` only for
device protocols that are not exposed by DXSVC, and document their framing and
error handling.

## Responsive game console I/O

For games, pair nonblocking `bdos(6, 0xff)` input with a bounded game-local
unsigned-byte output buffer drained by the existing `bios(4, byte)` helper.
Do not use normal stdout rendering: dcc's BDOS 2/9 output path can apply Ctrl-S
flow control (Left Arrow here) and consume other movement keys into look-ahead.
Flush visible updates and drain before storing into a full buffer; preserve
ANSI, `$` and all byte values. Keep the fix local, not in the runtime or firmware.

Read the [lessons and reference writer](../../../Apps/COMMON/RAW-CONSOLE.md)
before adding or changing a game's console path. It covers buffer sizing,
reserved BDOS 6 input selectors, dcc `static inline` byte-load patterns,
CPU-overhead trade-offs, and input-during-drawing/buffer-boundary tests.

## Deviations from standard C

**Types — a 16-bit machine:**

| Type | dcc | Note |
| ---- | --- | ---- |
| `int` / `short` | 16-bit | overflow at ±32767; use `long` + `%ld` for range |
| `long` | 32-bit | |
| `float` | 32-bit | **the only floating type** |
| `double` / `long double` | — | **not supported as a distinct type; use `float`** |
| `_Bool` / `bool` | 8-bit | First-class scalar type; `stdbool.h` aliases `bool` to `_Bool`; nonzero `_Bool` stores/casts/initializers/parameter loads/returns normalize to `1` |
| pointer / `size_t` / `ptrdiff_t` / `wchar_t` | 16-bit | flat 64 KB space |
| `char` | 8-bit **signed** | use `unsigned char` for bytes ≥ 0x80 / table indices |
| `FILE` | `int` | |

Multi-byte values are little-endian (Z80-native).

**Floating point is single-precision only:**

- Write `float`; unsuffixed constants (`3.14`) are already `float`, not `double`.
- No `float`→`double` promotion in varargs (there is no double), so
  `printf("%f", x)` consumes a 32-bit `float` directly — but **requires the
  `-ffloatio` build flag**; without it `%f` silently does nothing.
- `<math.h>` provides the full single-precision set (`sinf`/`expf`/`powf`/… each
  with an unsuffixed alias that stays single-precision), but the transcendentals
  are ~5–6-digit polynomial approximations.
- `atof` is a dcc extension returning `float` (not `double`); `strtod` is absent.

**The library is a subset.** A missing function is a **link** error
(`unresolved external`), not a compile error, so check
[references/library.md](./references/library.md) before assuming one exists.
Notably absent: `strtod`, `<locale.h>`/`<signal.h>`/`<time.h>`, and
some stdio entries (`fgetc`, `ungetc`, `rename`, …).

**printf/scanf are a subset.** No `+`/space/`#` flags and no `*`
width/precision; scanf is integer/string only (no `%f`, scansets, `%n`, `%p`).
Conversion tables in library.md.

**No stack/heap guard.** Heap and stack share memory and can collide silently.
Size the stack with `-stack N` (default 512); keep big buffers `static`/global.

**Source filenames MUST be 8.3 and uppercase-safe** (≤ 8-char base, ≤ 3-char
extension, no extra dots). `foo.c` → `FOO.COM`. A source
whose name violates 8.3 (e.g. `my_long_name.c`, `parse.test.c`) won't build —
ntvcm reports `argument is not a valid CP/M 8.3 filename`; rename the file when
you see that error.

**Missing `<...>` headers are silently ignored** — calls fall back to implicit
`int` and still link via the runtime, with no type-checking. A missing
`"..."` header is fatal. If standard calls compile but misbehave, check that
`-I` actually resolves the dcc headers.

## C99/C11 front-end compatibility dcc accepts (beyond C89)

These behave as standard C99: `for`-init declarations with loop scope, `//` line
comments, and block-scoped declarations (inner blocks shadow outer names).
`const`/`volatile`/`register`/`auto` are accepted but mostly inert (`const`
constant-folds initializers only — not read-only memory).
K&R function definitions are still accepted; prefer prototypes for new code.

`static inline` is the supported inline form for small helper functions, e.g.
`static inline int iabs(int v) { return v < 0 ? -v : v; }` (see
`Apps/disk-c-apps/CHESS/CHESS.C`). dcc's conformance table lists it as
"supported for a useful subset"; the `inline` keyword alone is accepted but
emitted as an ordinary function, and C99 external-`inline` linkage is not
implemented. dcc can
inline simple return-expression helpers, early-return `if` chains lowered to
conditional expressions, simple struct/pointer member accessors,
statement-context `void` helpers made of one or more expression statements such
as `*dst = value`, and scalar
`int`/pointer/`long`/`float` expression helpers. A value-returning `if`-branch
(or the top-level body) may also have side-effecting statements ahead of its
`return`, e.g. `if (tp >= tend) return 0; return tc[tp++];` or
`if (k > 0) { n++; return 1; } return 0;` — these are folded into comma
expressions rather than requiring a bare `return`. `++`/`--` inside an inlined
return expression is only allowed on operands that don't reach a parameter
(globals are fine; incrementing a parameter verbatim would mutate the caller's
argument expression once substituted). A guard `if` with no `return` and no
`else`, e.g. `if (sp <= 0) die("empty");` ahead of a later `return`, or as a
standalone statement in a `void` body, is also supported - the side effect
runs conditionally but the surrounding code executes unconditionally either
way. `void` helpers inline only when
called as a statement; their assignment/store expressions may contain ordinary
helper calls such as `*dst = clamp((long)*dst + v)`. When every call site inlines
and the function address is not taken,
the private out-of-line static helper body is removed; if a call cannot be
inlined safely, or if the function address is used, dcc keeps and calls that
private fallback body. Hidden
caller-frame temporaries preserve single evaluation for multi-use 16-bit
parameters such as `max(i++, j++)`; multi-use `long`/`float` parameters with
side-effecting arguments, inline bodies with local declarations, and unsupported
statement bodies fall back. Plain externally linked `inline` is parsed
for source compatibility but does not yet have C99 external-inline linkage
semantics or call-site inlining.

Inlining a helper called from many sites (e.g. a bytecode VM's per-opcode
memory accessor invoked from a dozen `switch` cases) duplicates its body at
each call site; on CP/M's small fixed address space this can grow a `nopeep`
(unoptimized) binary enough to shrink the room left for the program's own
heap, so a memory-hungry workload can start failing with an out-of-memory
error that has nothing to do with the inlined code's logic. This only
showed up in the harness's `nopeep` build - the `fast` (peephole-optimized)
build stayed small enough to pass - so treat a `nopeep`-only failure after
adding `static inline` as a size regression to check, not necessarily a
correctness bug: compare `.COM` size with and without the change, and
prefer leaving a many-call-site helper as a real function if inlining it
doesn't leave enough headroom.

dcc has a first-class C99-style `_Bool` scalar type: it is 1 byte wide, and
nonzero values normalize to `1` on `_Bool` stores, casts, initializers,
parameter loads, and returns. Include `stdbool.h` for the portable spellings
`bool`, `true`, and `false`. dcc also accepts practical front-end compatibility
used by common C99-era code: forward enum declarations are parsed as `int`-sized
enum types, including inside function prototypes and function-pointer
declarators such as `int (*member)(enum E value)`. C11 anonymous struct and
union members are accepted; members of anonymous aggregates are promoted for
ordinary member access, including nested forms, and aggregate initialization
through anonymous struct/union members is supported. GNU
`__attribute__((...))` annotations are skipped when they appear in supported
declaration positions.

Not implemented yet, but plausible front-end scope: C99 designated initializers,
C99 array designators, C99 compound literals, C99 variadic macros, GNU statement
expressions, `__builtin_expect`, and C11 `_Generic` for target-supported types.

Target-inapplicable or runtime-inapplicable exceptions: `double`/`long double`,
`long long`, 64-bit integer typedefs/operations, host ABI checks,
host-sized-int expectations, hosted byte-stream stdio behavior, wide-character
Unicode library behavior, POSIX services, locale, signal, time, C11 threads, and
C11 atomics.

Automatic one-dimensional VLAs with a simple identifier bound, such as
`char buf[n]`, are supported by reserving stack space at runtime. Keep them
small: heap and stack still share the CP/M transient program area and have no
guard beyond explicit stack checking.

**Identifiers:** full internal significance; externals stay distinct well past
C89's 6-char minimum (verified to ~13 chars), and only ~16+ identical leading
characters can silently collide at link time — make such a one-file helper
`static` if it ever matters. (This is *not* BDS C's 7-char rule.)

## Build and run

The standard build helper is `dccmake`, which runs the full CP/M pipeline.
Reserve `ntvcm` for build steps that explicitly invoke it, such as running
emulated M80 or L80.

**Build/run one program** (compile → peephole → strip runtime → M80 → L80):

```sh
dccmake foo.c dcc-output=FOO dcc-peep=true
```

### Test in the Altair interactive CP/M emulator

Use the Altair interactive emulator in the shared Apple container for runtime
verification. This exercises the project's CP/M, BIOS, terminal input/output,
and I/O adapter together. On first use, follow the [container setup](../../../docker/README.md).

1. Build the app with `dccmake` from its directory. Use `pwsh Apps/build-all.ps1`
   from the repo root when the test needs a full build and installation.
2. For a single `.COM`, use the native installer. This example stages `FOO`
   on drive C. Use the drive assigned by the app's folder and substitute the
   actual build output. Stop the emulator before installing to a mounted disk.

   ```sh
   python3 scripts/cpm-install-native.py \
     --image disks/512kb/drive_c_escape.img \
     --host-file Apps/disk-c-apps/FOO/build/FOO.COM \
     --cpm-file 0:FOO.COM
   ```

3. Launch the VS Code task **Run interactive CP/M emulator** or run
   `python3 scripts/z80_container.py start` from the repo root. After `A>`
   appears, switch to the target drive with `C:` and run `FOO`. Use the task
   terminal or open `http://127.0.0.1:8080/` for the browser terminal. The
   browser takes over input and output while connected.
4. Exercise the changed behavior and check its observable result. For a
   terminal app, check relevant keys, screen output, and return to the CP/M
   prompt. For DXSVC calls, check outcomes on this adapter. Error 5 means the
   requested service is unavailable on that backend.

For isolated or automated tests, use temporary copies of all four 512 KiB
images. Install the test binary into its target copy, then launch
`python3 external/z80-cpm-container/docker/start.py --disk-dir /path/to/copies`.
Pass `--skip-build` when the shared image is already prepared, and use distinct
`--web-port`, `--sound-port`, and `--console-port` values if the normal session
is running. The repo wrapper always uses `disks/512kb`. Drive the isolated
session through the launcher terminal or the browser and stop it when finished.

For source debugging, use **DCC CP/M: Debug active C file in Apple container**.
It builds with `-g` and installs the debug binary on a private snapshot of
drive B. Open `http://127.0.0.1:8081/` for debug target I/O.

**Persistent base disks and SBC copies.**

The normal start task mounts `disks/512kb/` read/write. CP/M edits change those
same base images that `Apps/build-all.ps1` installs into and copies; there is
no separate session-save command in this project.
Startup checks the size and filesystem of all four images with the container's
read-only `fsck.cpm -n` before refreshing A. Validation failures stop CP/M
startup without modifying disks; do not bypass checks or repair automatically.
Finish the CP/M application and stop with Ctrl+] in the task terminal before
building or copying. Ctrl+C is sent to CP/M for application interrupts.
Never run an installer alongside a writable emulator.

From `Apps`, choose:

```sh
pwsh ./build-all.ps1 -c /path/to/Z80ROMlessSBC/src/disks/native
pwsh ./build-all.ps1 -CloneOnly -c /path/to/Z80ROMlessSBC/src/disks/native
```

The first builds applications, replaces their destination files while preserving
unrelated files, then copies A-D. The second preserves all current disk files
without rebuilding. The existing destination folder is overwritten, including
D's database; stop the SBC emulator and save wanted changes first.
Use **Altair: Build apps and copy disks to Z80 SBC** or
**Altair: Copy current disks to Z80 SBC** for equivalent tasks; both prompt
for the SBC native directory. Neither flashes hardware.

Native installation uses the shared container's cpmtools, not host cpmtools.
The SBC validates the copied disks and patches A with its current CP/M, BDOS,
BIOS and AUTORUN before use. SBC session edits and ESP32 debug-snapshot edits
are not automatically copied back into ESP32 base disks.
See the [documented disk workflow](../../../docs/docs/en/90-appendices/10-build-and-install-cpm-apps.md#edit-base-disks-and-copy-to-the-z80-sbc).

**Compiler options.**

Use `dcc-peep=false` for an unoptimized build. `dccmake` also accepts common dcc
options and settings, for example:

```sh
dccmake foo.c dcc-output=FOO dcc-stack-bytes=768
dccmake foo.c bar.c dcc-output=FOO
dccmake foo.c dcc-output=FOO dcc-floatio=true
dccmake foo.c dcc-output=FOO dcc-include-directory=include dcc-define=DEBUG=1
```

For repeatable local builds, put settings in `dccmake.txt`:

```text
dcc-input=foo.c, bar.c
dcc-output=FOO
dcc-peep=true
dcc-stack-bytes=768
```

> The source and output names used by `dccmake` must be 8.3-clean (base ≤ 8
> chars, extension ≤ 3, no extra dots). ntvcm reports
> `argument is not a valid CP/M 8.3 filename` for a non-conforming name —
> rename the file when you see it.

**Useful `dcc` options:** `-o file` (output .mac), `-c`/`-module` (linkable
module), `-f`/`-ffloatio` (float printf), `-stack N`/`-s N`/`--stack N` (reserve
stack; default 512 — heap and stack share memory, **no guard**), `-I dir` (or
joined `-Idir`; repeatable), `-Dname[=v]`,
`-Uname`, `-v`, `-h`. `_DCC_=1` is always predefined.

**Finding the standard headers (`-I`).** dcc resolves `#include <stdio.h>` by
checking the current directory first, then each `-I` directory in order. The
bundled headers (`stdio.h`, `stdlib.h`, `string.h`, `math.h`, …) live in the
**dcc repo root**, so:

- Building **inside** the dcc repo: they're found
  automatically via the current directory — no `-I` needed.
- Building **elsewhere**: point dcc at the repo, e.g.
  `dcc -I /path/to/dcc myapp.c -o myapp.mac` (repeat `-I` for more dirs).

Gotcha: a `<...>` header that isn't found is **silently ignored** (you lose its
prototypes and fall back to implicit `int`, so calls still compile and link via
the runtime but without type-checking); a missing `"..."` header is a fatal
error. If standard calls compile yet misbehave, check that `-I` actually
resolves the dcc headers.

Notes: M80 needs CRLF (`dccmake` handles this). `RTLMIN.MAC` is generated per-app by
`dccrtlstrip` during the build — don't hand-edit it.

## Top pitfalls

The deviations above are the pitfalls. For worked examples (the `float` decimal
parser, `%f`/`-ffloatio`, 16-bit overflow, signed `char`, CP/M 8.3 names, the
stack/heap collision) see [references/pitfalls.md](./references/pitfalls.md);
for the full function inventory and `printf`/`scanf` conversion tables see
[references/library.md](./references/library.md).

## Workflow

1. **Plan for the deviations.** Floating point → single precision (no `double`);
   decimal parsing → a `float` parser (no `atof`); `time`/`signal`/`locale` →
   don't exist.
2. **Check the library** in [references/library.md](./references/library.md)
   before calling anything unverified — a missing function is a link error,
   not a compile error.
3. **Match repo conventions.** Read a nearby working program first. In the dcc
   repo, the exhaustive reference is
   [dcc-c89-reference-guide.md](dcc-c89-reference-guide.md) at the repo root.
4. **Build and test** in the [Altair interactive CP/M emulator](#test-in-the-altair-interactive-cpm-emulator).
   Set `dcc-floatio=true` if you use `%f`.
