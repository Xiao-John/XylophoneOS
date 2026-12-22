# Vim source and terminal candidate

The upstream commit and both the Git archive identity and the separately pinned
GitHub codeload archive are recorded in `source_lock.json`. The 9.1.0000 source
is an exploratory baseline. The complete terminal feature matrix and member
license review remain open.

A glibc huge terminal candidate has passed a bounded QEMU test of interactive
ASCII insertion, save, return to xsh, guest readback after a cold boot and
offline disk readback. The result binds its actual system, ELF, profile and
terminfo. It does not qualify full Vim. See the
[guest record](../../../docs/reports/vim_terminal_guest_20261129/README.md).

Use a verified glibc SDK/profile and the matching ncurses probe produced by
`scripts/probe_ncursesw.py` with `--build --xopen-source 700 --no-sigwinch`.
Generate xterm terminfo using `scripts/build_ncursesw_terminfo.py` with the
same probe. Build the candidate in a new directory:

```sh
python3 src/ports/vim/build_probe.py --archive VIM_ARCHIVE --sdk SDK_BUILD \
  --profile PROFILE_JSON --ncurses NCURSES_PROBE --output VIM_OUTPUT
python3 tests/vim_terminal_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --output GUEST_OUTPUT
```

The recipe records its cross-configuration assumptions and fails on mismatched
source archive, SDK/profile, ncurses library or generated public headers.
`vim_cv_getcwd_broken`, `vim_cv_tgetent` and other cross-probe assumptions
still require their exact upstream target probes. The build rejects the target
libc's `mkdtemp` and `flock` stubs and uses
Vim's mkdir-based temporary directory fallback. The target FAT backend does
not enforce mode 0700 or POSIX ownership, so the fallback does not establish
private-directory isolation. Missing HOME paths are skipped during internal
runtime expansion, while actual plugin paths still use Vim's own globbing.
The recipe produces an exploratory ELF, the complete upstream runtime tree and a build receipt.
The swap block reader also handles short successful reads from the XOS file service.

Patch `0007_nonblocking_wait.patch` keeps the first input check nonblocking
when a clock tick exhausts its timeout. Vim still checks for available bytes
once and can enter its normal indefinite wait after `updatetime` expires.
Run `python3 tests/vim_wait_deadline_host.py --archive VIM_ARCHIVE` to compare
the pinned and patched `inchar_loop` with a controlled clock. The earlier
guest run stopped after the background colour query. Its serial log alone
cannot identify which wait the guest entered.

## Extended guest checks

The following guest cases cover vimrc and plugin loading, temporary file
creation and cleanup, UTF-8 CJK, combining and emoji input, wide cursor movement,
both regexp engines' timed searches, FAT exhaustion, and injected block-write
EIO. Each command creates a fresh work disk and reports its exact input hashes.

```sh
python3 tests/vim_extended_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --output EXTENDED_OUTPUT
python3 tests/vim_block_fault_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --output FAULT_OUTPUT
python3 tests/vim_block_fault_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --event flush_to_disk --output FLUSH_OUTPUT
python3 tests/vim_block_fault_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --event flush_to_disk --no-backup --output DIRECT_OUTPUT
python3 tests/vim_timeout_guest.py --system SYSTEM_BUILD --candidate VIM_OUTPUT \
  --sdk SDK_BUILD --profile PROFILE_JSON --output TIMEOUT_OUTPUT
```

The timeout tests exercise bounded searches, both regexp engines, nested
search, subsequent successful searches, clock boundaries and injected clock
failures. Vim's interactive debugger state is outside those tests. The storage
tests cover FAT exhaustion and injected block write or flush errors during
backup preparation and direct writes. The direct flush error can leave an empty
file when backup is disabled, as Vim's warning states. Signal handling, job/terminal features,
concurrency, power loss and the complete upstream feature matrix
still need their own qualification.


## Full runtime and recovery subset

`VIM_OUTPUT/runtime` contains all files from the pinned upstream runtime,
including help, syntax and language files. The receipt binds the file count and
a tree digest. Install it onto an **offline** XOS FAT work disk with:

```sh
python3 src/ports/vim/install_runtime.py --build VIM_OUTPUT --disk WORK_DISK_IMAGE
python3 tests/vim_runtime_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --terminfo TERMINFO_DIR/terminfo/x/xterm --runtime VIM_OUTPUT/runtime \
  --output RUNTIME_GUEST_OUTPUT
```

The installer creates `/usr/share/vim/vim91` and refuses an existing
destination. If interrupted, installation can be partial; inspect and remove
that directory before retrying. It stages runtime files only; Vim, ncurses and
terminfo must be installed separately. The supported XPK path is:

```sh
python3 src/ports/vim/package_runtime.py --build VIM_OUTPUT \
  --profile PROFILE_JSON --output vim-runtime.xpk
# Place the XPK on the guest work disk, then inside the guest:
maint-run /usr/bin/xypm install /vim-runtime.xpk --sha256 XPK_SHA256
```

The package contains the entire runtime, upstream license and build receipt.
It is profile-bound and contains runtime data only; install a matching Vim ELF
and terminal/terminfo separately. XPK v1 path components now accept ASCII
parentheses while retaining the existing FAT alias and traversal restrictions.
Older xypm and boot-recovery binaries reject these paths; use a system and xypm
built with the updated validators.

For the tested persistence configuration, create `/undo` and `/swap` on the
writable work disk and put these options in the Vim startup file:

```vim
set undofile undodir=/undo
set directory=/swap swapsync=fsync
```

The guest test verifies every staged runtime file by offline hash readback,
loads help and Python syntax, reads persistent undo after restarting the guest,
and recovers a preserved swap after QEMU terminates with Vim still open. It
saves the recovered text and reads it in a further guest boot. These are
bounded tests; they do not establish power-loss or concurrent-editor behavior.
See the [runtime and recovery record](../../../docs/reports/vim_runtime_recovery_20261129/README.md) and the [XPK guest record](../../../docs/reports/vim_runtime_xpk_20261129/README.md).


Run the package install and reboot test with:

```sh
python3 tests/vim_xpk_guest.py --system SYSTEM_BUILD --vim VIM_OUTPUT/vim.elf \
  --xypm XYPM_ELF --profile PROFILE_JSON --package vim-runtime.xpk \
  --output XPK_GUEST_OUTPUT
```

## Combined release candidate

`package.py` produces the independently installable `thirdparty.vim` XPK,
including the Vim ELF, all runtime files, xterm terminfo, notices, the XOS
patches and build recipe. Its ELF has debug sections removed only after its
load image is compared against the bound original. The system supplies the
terminal service as an immutable boot image; install this package on a matching
system, then use `tty-run /usr/bin/vim`. The manual workflow selects Vim with `--port vim` and binds the candidate
to its source commit and SDK. It has read-only permissions.
A candidate is not a public release or full Vim qualification.

```sh
python3 src/ports/vim/package.py --build VIM_OUTPUT --ncurses NCURSES_PROBE \
  --terminfo TERMINFO_OUTPUT --sdk SDK_BUILD --profile PROFILE_JSON \
  --revision REVISION --output vim.xpk
python3 tests/vim_release_guest.py --system SYSTEM_BUILD --xypm XYPM_ELF \
  --profile PROFILE_JSON --package vim.xpk --output VIM_RELEASE_GUEST
```
