# f8770223 F24 BIOS platform topology boundary

Date: 2026-12-06. Parent: PR #569, `cfb5d68590b77e9f4eb5cc3a0ae2e7b662ad8cd3`.

## Scope and decisions

The shared BIOS file/disk loader now discovers and validates ACPI before enabling
paging. It normalizes the enabled MADT CPU hardware IDs and local-controller
address, plus the first supported DMAR profile, into an explicit boot_info v3.
This is a real loader call in `load_done_32`; no raw firmware pointer enters the
kernel. The current kernel accepts the new exact-size record and retains display
initialization for v1/v2/v3. The CPU/AP and DMA runtime consumers are separate
following modules, so this change does not enable SMP or DMA isolation.

`src/boot/x86/acpi.inc` bounds the BIOS RSDP search, validates both checksums and
E820-backed SDT extents, bounds tables at 64 KiB and root lists at 256 entries,
and rejects duplicate/overflowing/unsupported topology. Only xAPIC hardware
IDs from enabled MADT entries are admitted, up to four CPUs. CPUID processor
counts are not used to manufacture IDs. ACPI pointers above 4 GiB, enabled
x2APIC records, non-PC-AT profiles and malformed records are unsupported.

`src/boot/x86/dmar.inc`, contributed by the parallel F27 agent, accepts one
segment-zero INCLUDE_PCI_ALL unit and no scopes/RMRR/other structures. It records
unsupported separately from absent, and does not grant any DMA authority.
The boot ABI registration and architecture document describe all offsets,
version rejection and rollback compatibility. Existing reserved fields retain
exactly their previous meaning. All new code is Apache-2.0; existing licensing
and authorship are retained.

## Focused verification

Using host GCC 14.2.0, the production `boot_info_cases.cpp` plus
`core/boot_info.cpp` passed. The added v3 cases exercise a valid noncontiguous
hardware-ID list, duplicate IDs, overcapacity, unaligned controller addresses,
unsupported states, DMA width and zero-field consistency, and old-version
accessors. The initial command omitted the shared include directory and failed;
the corrected command used both `src/kernel/include` and `src/shared/include`.

`core/kernel_main.cpp`, `core/boot_info.cpp` and `platform/pc/display.cpp` passed
strict host object compilation with the repository's COMMON_FLAGS/X86_FLAGS.
Only a declaration build-info header was supplied; this is not a target link.

NASM 3.02 assembled both actual shared-loader consumers with `-Wall -Werror`
and the repository's deliberate flat-binary relocation exceptions. A declared
kernel layout was used because there is no linked target image: ISO-file loader
6,027 bytes, BIOS-disk loader 6,930 bytes, both inside the existing 16 KiB slot.
The declaration layout checks instruction syntax/size, not a booted image.

`NASM=... python3 tests/bios_acpi_host.py --output-dir "$XOS_F24_BUILD/acpi_host"`
passed nine production-parser control-flow cases: four noncontiguous CPU IDs,
duplicate MADT, checksum failure, CPU overcapacity, bad DMAR MMIO alignment,
unreported physical table address, above-4-GiB XSDT, invalid RSDP and absence.
The attempted native ELF32 execution was rejected by this environment (Exec
format error); a compatibility-selector attempt also failed. The committed
harness uses a clearly marked 64-bit stack/register-save adapter and redirects
the BIOS EBDA pointer read. It reads actual table bytes and a host-mapped BIOS
search window, while production flat 32-bit assembly is checked separately.
This is neither a native BIOS run nor an SMP guest qualification.

The matching NASM release archive SHA-256 was
`87336eba53b4acfe917424ab5d500d2b0054d9f5148d35c2273ccf2cfb712f0d`.
No compiler/assembler lock or repository build entry point was bypassed.

Cross GCC 16.2.0 / Binutils 2.47.20260726 and QEMU 11.1.3 are unavailable in this
environment. The fixed toolchain lock is unchanged. Full linked boot and 1/2/4
CPU guest qualification remain NOT_RUN; no earlier result is rebound to this
loader change.

## Next module

AP startup consumes the validated topology, with per-CPU GDT/TSS/IST and actual
IPI delivery. Runtime admission also needs scheduler ownership, a documented
kernel lock and per-page TLB reclamation acknowledgements before user threads
can execute on an AP. F27 consumes `boot_dma()` before granting bus mastering.
Neither consumer may treat unsupported firmware status as successful admission.
