PYTHON ?= python3
export NASM ?= nasm
export QEMU ?= qemu-system-x86_64
WORK_DISK_BACKEND ?= virtio

.PHONY: all build uefi dash disk install-iso run run_file run_install run_uefi libc-audit license-audit binutils-smoke run run_vga run_real_mode debug smoke clean
all: build

build:
	$(PYTHON) scripts/build.py --qemu-work-disk "$(WORK_DISK_BACKEND)"

uefi: build
	$(PYTHON) scripts/build_uefi.py

.PHONY: aarch64 run_aarch64 smoke_aarch64 aarch64_work disk_aarch64 run_aarch64_work smoke_aarch64_native
AARCH64_WORK_DISK ?= work_disk_aarch64.img
AARCH64_WORK_BUILD ?= build/aarch64_work
aarch64:
	$(PYTHON) scripts/build_aarch64.py

run_aarch64: aarch64
	$(PYTHON) scripts/run_aarch64.py

smoke_aarch64: aarch64
	$(PYTHON) tests/uefi_host.py
	$(PYTHON) tests/aarch64_boot_smoke.py

# Explicit trusted QEMU profile. The default build has no DMA grant.
aarch64_work:
	$(PYTHON) scripts/build_aarch64.py --trusted-virtio --build-dir "$(AARCH64_WORK_BUILD)"

.PHONY: aarch64_iso smoke_release_media
RELEASE_MEDIA ?= build/releases/$(shell cat VERSION)
MEDIA_TEST_OUTPUT ?= build/media_check/$(shell cat VERSION)

aarch64_iso: aarch64_work
	$(PYTHON) scripts/build_aarch64_iso.py --system "$(AARCH64_WORK_BUILD)" --output "$(RELEASE_MEDIA)/XOS-$(shell cat VERSION)-aarch64.iso"

smoke_release_media:
	$(PYTHON) tests/release_media_guest.py --assets "$(RELEASE_MEDIA)" --output "$(MEDIA_TEST_OUTPUT)"

disk_aarch64:
	$(PYTHON) scripts/make_work_disk.py "$(AARCH64_WORK_DISK)" --size-mib 512

run_aarch64_work: aarch64_work
	$(PYTHON) scripts/make_work_disk.py "$(AARCH64_WORK_DISK)" --size-mib 512
	$(PYTHON) scripts/run_aarch64.py --build-dir "$(AARCH64_WORK_BUILD)" --work-disk "$(AARCH64_WORK_DISK)"

smoke_aarch64_native: smoke_aarch64
	$(PYTHON) scripts/build_aarch64.py --trusted-virtio --build-dir "$(AARCH64_WORK_BUILD)"
	$(PYTHON) tests/aarch64_sdk_host.py --system "$(AARCH64_WORK_BUILD)"
	$(PYTHON) tests/aarch64_native_smoke.py --system "$(AARCH64_WORK_BUILD)" --denied build/aarch64

.PHONY: xew run_xew package_xew package_xew_pkg smoke_xew
xew:
	$(PYTHON) scripts/build_xew.py

run_xew: xew
	@build/xew

package_xew: xew
	$(PYTHON) scripts/package_xew.py

package_xew_pkg: xew
	$(PYTHON) scripts/package_xew_installer.py --output build/XEW-$(shell cat VERSION)-arm64.pkg

smoke_xew: package_xew
	$(PYTHON) tests/xew_host.py
	$(PYTHON) tests/aarch64_sdk_host.py --system build/xew_guest --platform apple_vz
	$(PYTHON) tests/xew_macos_smoke.py
	$(PYTHON) tests/xew_package_smoke.py

.PHONY: candidate
candidate:
	$(PYTHON) scripts/build_candidate.py --output "$(CANDIDATE_OUTPUT)" --qemu-work-disk "$(WORK_DISK_BACKEND)" $(CANDIDATE_ARGS)

dash: build
	$(PYTHON) scripts/build_dash.py

disk:
	$(PYTHON) scripts/make_work_disk.py

install-iso: build dash
	$(PYTHON) scripts/build_install_iso.py

libc-audit: build
	$(PYTHON) scripts/libc_audit.py

license-audit: build
	$(PYTHON) scripts/license_audit.py

# Explicit prepared Seed: ordinary build/smoke never downloads GNU sources.
binutils-smoke: build
	$(PYTHON) tests/binutils_smoke.py --seed-manifest "$(SEED_MANIFEST)"

run: install-iso
	$(PYTHON) scripts/run_qemu.py --install-iso

run_file: build
	$(PYTHON) scripts/run_qemu.py --iso-file

run_install: install-iso
	$(PYTHON) scripts/run_qemu.py --install-iso

run_uefi: uefi
	$(PYTHON) scripts/run_qemu.py --uefi

# Target name kept for user habits; now boots xos-install.iso (legacy floppy removed).
run_floppy: build
	$(PYTHON) scripts/run_qemu.py

run_vga: build
	$(PYTHON) scripts/run_qemu.py --iso-file --vga

run_real_mode: build
	$(PYTHON) scripts/run_qemu.py --real-mode

debug: build
	$(PYTHON) scripts/run_qemu.py --debug-port 1234

smoke: build
	$(PYTHON) tests/boot_smoke.py
	$(PYTHON) tests/kernel_smoke.py
	$(PYTHON) tests/task_smoke.py
	$(PYTHON) tests/process_smoke.py
	$(PYTHON) tests/file_smoke.py
	$(PYTHON) tests/persist_smoke.py
	$(PYTHON) tests/full_disk_smoke.py
	$(PYTHON) tests/libc_smoke.py
	$(PYTHON) tests/e08_storage_smoke.py
	$(PYTHON) tests/runtime_smoke.py
	$(PYTHON) scripts/license_audit.py

clean:
	$(PYTHON) scripts/build.py --clean

# Public-threading candidate: explicitly supplied, verified upstream sources.
THREADING_NEWLIB_PREFIX ?= .cache/xos_seed/threading_newlib/prefix
GCC_SOURCE ?= .cache/xos_seed/threading_sources/gcc-16.2.0
.PHONY: threading-newlib threading-sdk threading-probes threading-smoke
threading-newlib:
	$(PYTHON) scripts/build_threading_newlib.py --archive "$(NEWLIB_ARCHIVE)"
threading-sdk:
	$(PYTHON) scripts/build_threading_sdk.py --newlib-prefix "$(THREADING_NEWLIB_PREFIX)" --gcc-source "$(GCC_SOURCE)" --cpp
threading-probes:
	$(PYTHON) scripts/build_threading_probes.py
# Keep the shared build stages and guest checks sequential even under make -j.
threading-smoke:
	$(PYTHON) scripts/build.py --qemu-work-disk "$(WORK_DISK_BACKEND)"
	$(PYTHON) scripts/build_threading_sdk.py --newlib-prefix "$(THREADING_NEWLIB_PREFIX)" --gcc-source "$(GCC_SOURCE)" --cpp
	$(PYTHON) scripts/build_threading_probes.py
	$(PYTHON) tests/threading_compile_checks.py
	$(PYTHON) tests/threading_smoke.py
	$(PYTHON) tests/threading_pthread_smoke.py
	$(PYTHON) tests/threading_cpp_smoke.py
	$(PYTHON) tests/process_smoke.py
	$(PYTHON) tests/runtime_smoke.py
	$(PYTHON) tests/task_smoke.py
	$(PYTHON) tests/libc_smoke.py
	$(PYTHON) tests/persist_smoke.py
	$(PYTHON) scripts/license_audit.py
	$(PYTHON) scripts/threading_qualification.py

.PHONY: boot boot_grub fetch_grub smoke_boot
boot:
	$(PYTHON) scripts/boot_manager.py build --output build/boot/direct

fetch_grub:
	$(PYTHON) scripts/boot_manager.py fetch-grub

boot_grub: boot
	$(PYTHON) scripts/boot_manager.py fetch-grub
	$(PYTHON) scripts/boot_manager.py pack --mode grub --output build/boot/grub_efi

smoke_boot: boot_grub
	$(PYTHON) tests/uefi_host.py
	$(PYTHON) tests/boot_manager_host.py
	$(PYTHON) tests/boot_manager_smoke.py

# Distinct work and recovery builds per ISA. Keep all stages serial under -j.
.PHONY: boot_work boot_grub_work smoke_boot_work smoke_boot_delivery
BOOT_WORK ?= build/boot_work
BOOT_RESCUE ?= $(BOOT_WORK)/rescue
boot_work:
	$(PYTHON) scripts/build_aarch64.py --build-dir "$(BOOT_RESCUE)/aarch64"
	$(PYTHON) scripts/build.py --output-dir "$(BOOT_RESCUE)/x86_64" --quiet-demos-on-launch
	$(PYTHON) scripts/boot_manager.py build --trusted-virtio --inputs "$(BOOT_WORK)" --rescue-inputs "$(BOOT_RESCUE)" --output "$(BOOT_WORK)/direct"

boot_grub_work: boot_work
	$(PYTHON) scripts/boot_manager.py fetch-grub --inputs "$(BOOT_WORK)"
	$(PYTHON) scripts/boot_manager.py pack --mode grub --inputs "$(BOOT_WORK)" --rescue-inputs "$(BOOT_RESCUE)" --output "$(BOOT_WORK)/grub_efi"

smoke_boot_work: boot_grub_work
	$(PYTHON) tests/uefi_host.py
	$(PYTHON) tests/boot_manager_host.py --inputs "$(BOOT_WORK)"
	$(PYTHON) tests/boot_manager_smoke.py --inputs "$(BOOT_WORK)" --arm-rescue "$(BOOT_RESCUE)/aarch64" --pc-rescue "$(BOOT_RESCUE)/x86_64" --output "$(BOOT_WORK)/matrix"

# Use a fresh BOOT_WORK for the complete boot and installation evidence.
smoke_boot_delivery: smoke_boot_work
	$(PYTHON) tests/boot_identical_kernel_guest.py --inputs "$(BOOT_WORK)" --rescue-inputs "$(BOOT_RESCUE)" --output "$(BOOT_WORK)/identical_kernel"
	$(PYTHON) tests/boot_payload_guest.py --inputs "$(BOOT_WORK)" --rescue-inputs "$(BOOT_RESCUE)" --output "$(BOOT_WORK)/payload"
