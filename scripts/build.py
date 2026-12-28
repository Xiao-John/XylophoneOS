# SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
# Historical MIT base and pre-migration Apache-2.0 grants are retained.
"""Build the BIOS x86-64 kernel and the retained real-mode exercise image."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
from toolchain import LOCK, TARGET, COMMON_FLAGS, X86_FLAGS, audit, tool, output
from user_build import build_users
from release_version import read_release_version
from lwip_service_build import configuration as network_configuration, load_static_profile
from dhcp_profile import load_dhcp_profile
from resource_capacity_manifest import resource_capacity_manifest_entry, write_resource_profile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
SECTOR_SIZE = 512
STAGE_TWO_SECTORS = 16
IMAGE_SIZE = 1440 * 1024


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def capture_xypm_catalog(path):
    """Validate one captured byte sequence, retaining its original identity."""
    from xypm_format import MAX_MANIFEST
    from xypm_ghcr_catalog import load_catalog
    binding = {"xypm_ghcr_catalog": None, "xypm_ghcr_catalog_sha256": None,
               "xypm_ghcr_catalog_header": None}
    if path is None:
        return binding
    with Path(path).open('rb') as stream:
        original = stream.read(MAX_MANIFEST + 1)
    # The existing strict validator accepts a path. Give it only the captured
    # bytes, so parsing and hashing cannot observe two different source reads.
    with tempfile.TemporaryDirectory(prefix='xos-ghcr-catalog-') as directory:
        snapshot = Path(directory) / 'catalog.json'
        snapshot.write_bytes(original)
        catalog = load_catalog(snapshot)
    digest = sha256(original)
    if file_sha256(Path(path)) != digest:
        raise ValueError('GHCR catalog changed during capture')
    binding.update(xypm_ghcr_catalog=catalog, xypm_ghcr_catalog_sha256=digest,
                   xypm_ghcr_catalog_header='xypm_ghcr_catalog.hpp')
    return binding


def bind_xypm_catalog_artifact(path, binding, build):
    """Refuse changed inputs/header before publishing the system manifest."""
    from xypm_ghcr_catalog import header
    if path is None:
        if any(value is not None for value in binding.values()):
            raise ValueError('GHCR catalog binding without an input')
        return {}
    if file_sha256(Path(path)) != binding['xypm_ghcr_catalog_sha256']:
        raise ValueError('GHCR catalog changed during build')
    name = binding['xypm_ghcr_catalog_header']
    generated = (build / name).read_bytes()
    if generated != header(binding['xypm_ghcr_catalog']).encode('utf-8'):
        raise ValueError('GHCR catalog header changed during build')
    return {name: {"bytes": len(generated), "sha256": sha256(generated)}}


def main():
    from xypm_ghcr_catalog import header
    global BUILD
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--clean", action="store_true")
    parser.add_argument("--output-dir", type=Path, default=BUILD)
    parser.add_argument("--descriptor-capacity", type=int,
                        help="build matching Files and native SDK with 32..512 FDs (multiple of 32); default 256")
    parser.add_argument("--files-handle-capacity", type=int,
                        help="select 32..512 Files handles per session (default matches FD capacity)")
    parser.add_argument("--files-object-capacity", type=int,
                        help="select 32..512 global Files objects and FatFs locks")
    parser.add_argument("--files-description-capacity", type=int,
                        help="select 32..2048 global Files open descriptions (default is FD capacity times four)")
    parser.add_argument("--vma-anonymous-capacity", type=int,
                        help="select 32..4096 anonymous fragments per process (default 256)")
    parser.add_argument("--vma-other-capacity", type=int,
                        help="select 32..4096 nonanonymous records per process (default 512)")
    parser.add_argument("--qemu-work-disk", choices=("virtio", "ata"),
                        help="QEMU PC profile: modern Virtio at 06.0 with trusted DMA, or legacy ATA without DMA")
    parser.add_argument("--virtio-block-instance", type=int,
                        help="seal Files storage to this modern Virtio PCI instance (1+BDF); 0 keeps ATA")
    parser.add_argument("--nvme-block-instance", type=int, default=0,
                        help="seal Files storage to NVMe namespace 1 at this PCI instance (1+BDF)")
    parser.add_argument("--dma-remapping-required", action="store_true",
                        help="require pre-allocator Intel VT-d isolation for root-bus NVMe; fail closed if unsupported")
    parser.add_argument("--trusted-dma-without-remapping", action="store_true",
                        help="enable legacy unremapped DMA only for trusted devices; outside the malicious-device boundary")
    parser.add_argument("--driver-autostart", choices=("off", "net", "pcm", "net,pcm", "raw", "raw,pcm"),
                        default="off", help="Xsh boot policy for matching Virtio devices on PC")
    parser.add_argument("--net-dns-probe", action="store_true",
                        help="build an isolated Xsh diagnostic with the private resolver")
    parser.add_argument("--net-dhcp-profile", type=Path,
                        help="seal DHCP lease authority and application egress into an isolated installation")
    parser.add_argument("--xypm-ghcr-catalog", type=Path, help="seal approved GHCR package pins into Xsh")
    parser.add_argument("--net-static-profile", type=Path,
                        help="seal a static resolver and NIC selection into the installed system")
    parser.add_argument("--desktop-boot", action="store_true",
                        help="start Xsh and its installed desktop on boot, without the serial debug prompt")
    parser.add_argument("--quiet-demos-on-launch", action="store_true",
                        help="stop boot demos before Xsh launches an external ELF unless demo keep was selected")
    parser.add_argument("--application-volume-start", type=int, default=0,
                        help="sealed application region start in 4096-byte blocks; 0 selects the whole device")
    parser.add_argument("--application-volume-blocks", type=int, default=0,
                        help="enable an existing application volume of this many 4096-byte blocks (minimum 67)")
    parser.add_argument("--capacity-probe", action="store_true",
                        help="link a verified kernel section and a >128 KiB boot module for capacity gates")
    parser.add_argument("--capacity-probe-mib", type=int, default=5,
                        help="size of the explicit capacity probe (1..128 MiB)")
    parser.add_argument("--terminal-supervisor-probe", action="store_true",
                        help="build a dedicated test supervisor; requires an isolated output directory")
    parser.add_argument("--ncurses-supervisor-probe", action="store_true",
                        help="build a dedicated ncurses test supervisor; requires an isolated output directory")
    parser.add_argument("--dynamic-terminal-supervisor", type=Path,
                        help="bind an independently built approved-root terminal test supervisor; isolated output only")
    parser.add_argument("--clock-irq-probe", action="store_true",
                        help="link a test-only generic clock/IRQ audit command, excluded from default images")
    parser.add_argument("--gpu-dma-page-limit", type=int, default=512,
                        help="kernel VirtIO-GPU DMA page budget; low values are explicit fault profiles")
    parser.add_argument("--gpu-poll-limit", type=int, default=10000000,
                        help="bounded VirtIO-GPU completion polls; zero is an explicit timeout profile")
    parser.add_argument("--vm1-probe", action="store_true", help="enable isolated VM1 test-only syscall 67")
    parser.add_argument("--cow1-probe", action="store_true", help="enable isolated COW1 page-table self-check")
    parser.add_argument("--eager-fork", action="store_true", help="use the eager-copy fork control profile")
    parser.add_argument("--files-uncertain-probe", action="store_true",
                        help="test-only post-commit Files OPEN/CLOSE reply loss; isolated output required")
    parser.add_argument("--glibc-files-death-probe", action="store_true",
                        help="test-only files self-exit trigger; requires an isolated output directory")
    parser.add_argument("--files-private-storage-probe", action="store_true",
                        help="test-only private storage on a formatted disposable work disk")
    parser.add_argument("--files-private-client-probe", action="store_true",
                        help="test-only boot delegation to a private slot client")
    parser.add_argument("--pumpkin-durable-probe", action="store_true",
                        help="test-only durable daemon over the private files lease")
    parser.add_argument("--pumpkin-anchored-probe", action="store_true",
                        help="headless developer test with an exclusive COM1 generation proxy")
    parser.add_argument("--pumpkin-provisioning-store", action="store_true",
                        help="explicit v2 private-region application/catalog transaction profile")
    parser.add_argument("--pumpkin-catalog-fixture", type=Path,
                        help="explicit two-generation catalog test fixture; requires provisioning")
    parser.add_argument("--pumpkin-launch-probe", action="store_true",
                        help="isolated provisioning launch fixture with authenticated sys84 control")
    parser.add_argument("--pumpkin-launch-storage-lease", action="store_true",
                        help="explicit 300-second backing lease for the isolated provisioning launch fixture")
    parser.add_argument("--pumpkin-native-login", action="store_true",
                        help="exercise trusted credential delivery in the anchored developer profile")
    parser.add_argument("--pumpkin-user-login", action="store_true",
                        help="enable the private operator enrollment and login entry")
    parser.add_argument("--pumpkin-deployment-realm",
                        help="bind a unique installation realm to the explicit operator login image")
    desktop_group = parser.add_mutually_exclusive_group()
    desktop_group.add_argument("--pumpkin-mu1-session-elf", type=Path,
                               help="bind the verified MU1 launcher for a resident Pumpkin desktop session")
    desktop_group.add_argument("--pumpkin-mobius-elf", type=Path,
                               help="bind the selected Mobius ELF into the private desktop login profile")
    parser.add_argument("--pumpkin-user-resource", action="store_true",
                        help="enable a sealed resource for the private operator login entry")
    parser.add_argument("--pumpkin-named-resource-store", action="store_true",
                        help="enable named resources in the anchored replay or operator broker profile")
    args = parser.parse_args()
    if args.qemu_work_disk:
        if (args.virtio_block_instance is not None or args.nvme_block_instance or
                args.trusted_dma_without_remapping or args.dma_remapping_required):
            parser.error("--qemu-work-disk conflicts with explicit PCI or DMA settings")
        if args.qemu_work_disk == "virtio":
            args.virtio_block_instance = 49
            args.trusted_dma_without_remapping = True
    if args.virtio_block_instance is None:
        args.virtio_block_instance = 0
    if args.driver_autostart != "off" and (args.dynamic_terminal_supervisor or args.terminal_supervisor_probe or
            args.ncurses_supervisor_probe or args.pumpkin_anchored_probe):
        parser.error("--driver-autostart requires the normal Xsh supervisor")
    if args.driver_autostart.startswith("raw") and (args.net_static_profile or args.net_dhcp_profile):
        parser.error("a sealed network installation requires stack mode")
    resource_options = {'descriptor_capacity': args.descriptor_capacity,
                        'files_handle_capacity': args.files_handle_capacity,
                        'files_object_capacity': args.files_object_capacity,
                        'files_description_capacity': args.files_description_capacity,
                        'vma_anonymous_capacity': args.vma_anonymous_capacity,
                        'vma_other_capacity': args.vma_other_capacity}
    try:
        resource_policy = resource_capacity_manifest_entry(**resource_options)
    except ValueError as error:
        parser.error(str(error))
    if not 1 <= args.capacity_probe_mib <= 128:
        parser.error("capacity probe size must be 1..128 MiB")
    if not 0 <= args.virtio_block_instance <= 65536:
        parser.error("Virtio block instance must be 0 (ATA) or 1 + a 16-bit PCI BDF")
    if not 0 <= args.nvme_block_instance <= 65536:
        parser.error("NVMe block instance must be 0 (disabled) or 1 + a 16-bit PCI BDF")
    if args.virtio_block_instance and args.nvme_block_instance:
        parser.error("select only one sealed Files storage backend")
    if args.dma_remapping_required and args.trusted_dma_without_remapping:
        parser.error("select VT-d isolation or trusted unremapped DMA, not both")
    if args.dma_remapping_required and not 1 <= args.nvme_block_instance <= 256:
        parser.error("required VT-d profile needs a sealed root-bus NVMe PCI instance (1..256)")
    if (args.virtio_block_instance or args.nvme_block_instance) and not (
            args.dma_remapping_required or args.trusted_dma_without_remapping):
        parser.error("PCI storage requires VT-d isolation or explicit trusted unremapped DMA")
    storage_instance = args.nvme_block_instance or args.virtio_block_instance
    storage_configuration = {
        "backend": "nvme_pcie_nvm" if args.nvme_block_instance else
                   "virtio_blk_modern" if args.virtio_block_instance else "ata_primary_master",
        "pci_instance": storage_instance,
        "sector_bytes": 512, "max_transfer_sectors": 8,
        "authority": "initial_files_sealed_device" if storage_instance else "legacy_files_block_access",
    }
    if (args.application_volume_start < 0 or args.application_volume_blocks < 0 or
            args.application_volume_start + args.application_volume_blocks > (2**64 - 1) // 8 or
            (args.application_volume_blocks and args.application_volume_blocks < 67) or
            (args.application_volume_start and not args.application_volume_blocks)):
        parser.error("invalid application-volume extent")
    storage_configuration["application_volume"] = {
        "start_block": args.application_volume_start, "blocks": args.application_volume_blocks,
        "block_bytes": 4096, "authority": "authenticated_files_delegation", "uid": 1, "gid": 1}
    if args.nvme_block_instance:
        storage_configuration["namespace_id"] = 1
    storage_configuration["dma_remapping"] = (
        "intel_vtd_required" if args.dma_remapping_required else
        "trusted_device_no_iommu" if args.trusted_dma_without_remapping else
        "dma_denied")
    if args.eager_fork and args.cow1_probe:
        parser.error("select eager control or the opt-in COW1 probe, not both")
    if args.cow1_probe and (not args.vm1_probe or args.output_dir.resolve() == BUILD):
        parser.error("COW1 probe requires --vm1-probe and an isolated output directory")
    if not 1 <= args.gpu_dma_page_limit <= 4096 or not 0 <= args.gpu_poll_limit <= 100000000:
        parser.error("invalid VirtIO-GPU diagnostic budget")
    gpu_config = {"dma_page_limit": args.gpu_dma_page_limit, "poll_limit": args.gpu_poll_limit}
    if args.output_dir.is_symlink():
        parser.error("output directory must not be a symlink")
    BUILD = args.output_dir.resolve()
    if args.desktop_boot:
        args.quiet_demos_on_launch = True
    if args.dynamic_terminal_supervisor and (BUILD == ROOT / "build" or
            any(value for name, value in vars(args).items() if name.endswith('_probe')) or
            args.pumpkin_anchored_probe or args.pumpkin_durable_probe or
            args.pumpkin_user_login or args.files_private_client_probe or args.files_private_storage_probe or
            args.net_dns_probe or args.net_static_profile or args.net_dhcp_profile or args.quiet_demos_on_launch):
        parser.error("dynamic terminal supervisor requires its own isolated default mechanism profile")
    if args.net_dns_probe and (BUILD == ROOT / "build" or args.pumpkin_anchored_probe or
                               args.terminal_supervisor_probe or args.ncurses_supervisor_probe):
        parser.error("--net-dns-probe requires an isolated output and the Xsh supervisor")
    xypm_catalog_binding = capture_xypm_catalog(args.xypm_ghcr_catalog)
    catalog = xypm_catalog_binding['xypm_ghcr_catalog']
    if catalog and not args.net_static_profile:
        parser.error("--xypm-ghcr-catalog requires --net-static-profile")
    if args.net_static_profile and (BUILD == ROOT / "build" or args.net_dns_probe or
                                    args.pumpkin_anchored_probe or args.terminal_supervisor_probe or
                                    args.ncurses_supervisor_probe):
        parser.error("--net-static-profile requires isolated output and the normal Xsh supervisor")
    if args.net_dhcp_profile and (BUILD == ROOT / "build" or args.net_static_profile or args.net_dns_probe or
                                  args.pumpkin_anchored_probe or args.terminal_supervisor_probe or args.ncurses_supervisor_probe):
        parser.error("--net-dhcp-profile requires isolated output and the normal Xsh supervisor")
    try:
        net_dhcp_profile = load_dhcp_profile(args.net_dhcp_profile) if args.net_dhcp_profile else None
        net_static_profile = load_static_profile(args.net_static_profile) if args.net_static_profile else None
    except (OSError, ValueError) as error:
        parser.error(str(error))
    internal_build = BUILD == ROOT / "build" or ROOT / "build" in BUILD.parents
    if not internal_build:
        if BUILD == ROOT or ROOT in BUILD.parents or BUILD in ROOT.parents:
            parser.error("external output must not contain or overwrite the source tree")
        marker = BUILD / ".xos-build-directory"
        expected_marker = str(ROOT.resolve()) + "\n"
        if BUILD.exists() and any(BUILD.iterdir()) and (
                not marker.is_file() or marker.read_text() != expected_marker):
            parser.error("external output must be empty or a marked build of this source tree")
        if args.clean and not marker.is_file():
            parser.error("refusing to clean an unmarked external output directory")
    if args.vm1_probe and BUILD == ROOT / "build":
        parser.error("VM1 probe requires an isolated build subdirectory")
    if args.files_uncertain_probe and BUILD == ROOT / "build":
        parser.error("Files uncertainty probe requires an isolated build subdirectory")
    if args.glibc_files_death_probe and BUILD == ROOT / "build":
        parser.error("glibc files death probe requires an isolated build subdirectory")
    private_profiles = (args.files_private_storage_probe, args.files_private_client_probe,
                        args.pumpkin_durable_probe, args.pumpkin_anchored_probe)
    if args.pumpkin_provisioning_store and (not args.pumpkin_anchored_probe or
                                          args.pumpkin_named_resource_store or args.pumpkin_native_login):
        parser.error("provisioning requires its dedicated anchored profile")
    if args.pumpkin_catalog_fixture is not None and not args.pumpkin_provisioning_store:
        parser.error("catalog fixture requires the dedicated provisioning profile")
    launch_probe = args.pumpkin_launch_probe or args.pumpkin_catalog_fixture is not None
    if (args.pumpkin_launch_probe or args.pumpkin_launch_storage_lease) and (
            not args.pumpkin_provisioning_store or not launch_probe or BUILD == ROOT / "build"):
        parser.error("launch probe/lease requires provisioning and an isolated explicit launch fixture")
    launch_metadata = ({"pumpkin_launch_probe": True} if launch_probe else {})
    if args.pumpkin_launch_storage_lease:
        launch_metadata["pumpkin_launch_storage_lease"] = {"profile": "launch_acceptance", "duration_ns": 300_000_000_000}
    if args.pumpkin_native_login and not args.pumpkin_anchored_probe:
        parser.error("native Pumpkin login requires the anchored developer profile")
    if args.pumpkin_user_login and not args.pumpkin_native_login:
        parser.error("operator login requires the native Pumpkin developer profile")
    deployment = {}
    if args.pumpkin_deployment_realm is not None:
        if not (args.pumpkin_user_login or args.pumpkin_provisioning_store):
            parser.error("a Pumpkin deployment realm requires the private operator login or provisioning profile")
        from pumpkin_generation_provider import deployment_realm

        try:
            deployment = {"pumpkin_deployment_realm": deployment_realm(args.pumpkin_deployment_realm).hex()}
        except ValueError as error:
            parser.error(str(error))
    desktop_image = args.pumpkin_mu1_session_elf or args.pumpkin_mobius_elf
    if desktop_image is not None and not args.pumpkin_user_login:
        parser.error("Pumpkin Mobius requires the private operator login profile")
    if args.pumpkin_user_resource and not args.pumpkin_user_login:
        parser.error("operator resource access requires the private Pumpkin login profile")
    if args.pumpkin_named_resource_store and (not args.pumpkin_anchored_probe or
                                             (args.pumpkin_native_login and not args.pumpkin_user_resource)):
        parser.error("named resource storage requires the anchored replay or operator broker profile")
    if any(private_profiles) and BUILD == ROOT / "build":
        parser.error("files private storage probe requires an isolated build subdirectory")
    if sum(private_profiles) > 1:
        parser.error("select only one private storage test profile")
    if args.pumpkin_anchored_probe and (args.terminal_supervisor_probe or args.ncurses_supervisor_probe):
        parser.error("the anchored probe owns the test supervisor and COM1")
    if args.terminal_supervisor_probe and args.ncurses_supervisor_probe:
        parser.error("select at most one test supervisor")
    if args.quiet_demos_on_launch and (args.terminal_supervisor_probe or
                                       args.ncurses_supervisor_probe or args.pumpkin_anchored_probe):
        parser.error("--quiet-demos-on-launch requires the normal Xsh supervisor")
    if (args.terminal_supervisor_probe or args.ncurses_supervisor_probe) and BUILD == ROOT / "build":
        parser.error("terminal supervisor probe requires an isolated build subdirectory")
    if args.clean:
        # One fixed generated directory only. Never walk or clean the workspace.
        if BUILD.is_symlink():
            raise SystemExit("Refusing to clean a symlinked build directory")
        if BUILD.exists():
            shutil.rmtree(BUILD)
        return
    if BUILD.is_symlink():
        raise SystemExit("Refusing a symlinked build directory")
    nasm = shutil.which(os.environ.get("NASM", "nasm"))
    if not nasm:
        raise SystemExit("NASM not found; install it or set NASM=/path/to/nasm")
    BUILD.mkdir(parents=True, exist_ok=True)
    if not internal_build:
        (BUILD / ".xos-build-directory").write_text(expected_marker)
    resource_include = BUILD / "resource_include"
    write_resource_profile(resource_include, **resource_options)
    catalog_metadata = {}
    if args.pumpkin_catalog_fixture is not None:
        from pumpkin_catalog_fixture import emit
        catalog_metadata = emit(args.pumpkin_catalog_fixture, BUILD / "pumpkin_catalog_fixture.hpp")
    # Bind the relocated cross compiler to the exact selected target tools.
    # This environment belongs only to this build process, not native host tests.
    target_tools = BUILD / "target_tools"
    if target_tools.is_symlink():
        raise SystemExit("Refusing a symlinked target-tool directory")
    target_tools.mkdir(exist_ok=True)
    for name in ("as", "ld"):
        link = target_tools / name
        if link.is_symlink():
            link.unlink()
        elif link.exists():
            if not link.is_file() or not os.path.samefile(link, Path(tool(name)).resolve()):
                raise SystemExit(f"Refusing to overwrite an unrelated target tool: {link}")
            continue
        target = Path(tool(name)).resolve()
        try:
            link.symlink_to(target)
        except OSError as error:
            if os.name != "nt" or getattr(error, "winerror", None) != 1314:
                raise
            os.link(target, link)
    os.environ["COMPILER_PATH"] = str(target_tools)
    versions = audit()
    terminal_binary = terminal_report = None
    terminal_metadata = {}
    if args.dynamic_terminal_supervisor:
        from build_dynamic_terminal_supervisor import bind_supervisor, verify_native_payload
        terminal_binary, terminal_binding, terminal_report = bind_supervisor(args.dynamic_terminal_supervisor, ROOT)
        terminal_metadata = {"dynamic_terminal_probe": terminal_binding}
    if (TARGET["architecture"], TARGET["platform"], TARGET["firmware"]) != ("x86_64", "pc", "bios"):
        raise SystemExit("This builder targets x86_64 / PC / BIOS. Use build_aarch64.py for virt")
    sources = [ROOT / "Makefile", ROOT / "VERSION", ROOT / "LICENSE", ROOT / "NOTICE"]
    sources.extend(p for p in sorted((ROOT / "licenses").glob("*")) if p.is_file())
    for folder in ("src", "scripts", "tests", "config"):
        sources.extend(p for p in sorted((ROOT / folder).rglob("*"))
                       if p.suffix in (".asm", ".s", ".sh", ".inc", ".py", ".cpp", ".hpp", ".c", ".h", ".ld", ".json", ".lldb", ".patch"))
    source_hashes = {str(p.relative_to(ROOT)): sha256(p.read_bytes()) for p in sources}
    desktop_metadata = {}
    if desktop_image is not None:
        if not desktop_image.is_file():
            parser.error("select a regular Mobius ELF")
        with desktop_image.open("rb") as executable:
            source = os.fstat(executable.fileno())
            if not stat.S_ISREG(source.st_mode) or not 64 <= source.st_size < 2**32:
                parser.error("select a regular Mobius ELF within the file protocol size")
            if executable.read(6) != b"\x7fELF\x02\x01":
                parser.error("select a little-endian ELF64 Mobius executable")
            executable.seek(0)
            digest = hashlib.file_digest(executable, "sha256").hexdigest()
            final = os.fstat(executable.fileno())
            if (source.st_size, source.st_mtime_ns, source.st_ctime_ns) != (
                    final.st_size, final.st_mtime_ns, final.st_ctime_ns):
                parser.error("Mobius executable changed during binding")
        resident = args.pumpkin_mu1_session_elf is not None
        name = "pumpkin_mu1_controller" if resident else "pumpkin_mobius_executable"
        desktop_metadata = {name: {"sha256": digest, "bytes": source.st_size}}
        code = ", ".join(f"0x{byte:02x}" for byte in bytes.fromhex(digest))
        (BUILD / "pumpkin_desktop_binding.hpp").write_text(
            f"inline constexpr xos::execution::image_receipt pumpkin_mobius_executable"
            f"{{{{{code}}}, {source.st_size}u}};\n"
            f"inline constexpr bool pumpkin_mu1_session = {str(resident).lower()};\n")
    source_digest = sha256(json.dumps({"sources": source_hashes, "capacity_probe": args.capacity_probe,
                                      "resource_capacity": resource_policy,
                                      "capacity_probe_mib": args.capacity_probe_mib,
                                      "storage_backend": storage_configuration,
                                      "driver_autostart": args.driver_autostart,
                                      "terminal_supervisor_probe": args.terminal_supervisor_probe,
                                      "ncurses_supervisor_probe": args.ncurses_supervisor_probe,
                                      "clock_irq_probe": args.clock_irq_probe, "vm1_probe": args.vm1_probe,
                                      "cow1_probe": args.cow1_probe, "cow_fork": not args.eager_fork,
                                      "glibc_files_death_probe": args.glibc_files_death_probe,
                                      "files_uncertain_probe": args.files_uncertain_probe,
                                      "files_private_storage_probe": args.files_private_storage_probe,
                                      "files_private_client_probe": args.files_private_client_probe,
                                      "pumpkin_durable_probe": args.pumpkin_durable_probe,
                                      **({"pumpkin_anchored_probe": True} if args.pumpkin_anchored_probe else {}),
                                      **({"pumpkin_native_login": True} if args.pumpkin_native_login else {}),
                                      **({"pumpkin_user_login": True, "pumpkin_operator_protocol": 2}
                                         if args.pumpkin_user_login else {}),
                                      **deployment, **desktop_metadata, **catalog_metadata, **launch_metadata, **terminal_metadata,
                                      **({"pumpkin_user_resource": True} if args.pumpkin_user_resource else {}),
                                      **({"desktop_boot": True} if args.desktop_boot else {}),
                                      **({"quiet_demos_on_launch": True} if args.quiet_demos_on_launch else {}),
                                      **({"pumpkin_named_resource_store": True} if args.pumpkin_named_resource_store else {}),
                                      **({"pumpkin_provisioning_store": 1} if args.pumpkin_provisioning_store else {}),
                                      **xypm_catalog_binding,
                                      "virtio_gpu": gpu_config,
                                      "network_service": network_configuration(ROOT, args.net_dns_probe, net_static_profile, net_dhcp_profile)}, sort_keys=True).encode())
    build_id = source_digest[:16]
    eggs = int(TARGET["easter_eggs"])
    (BUILD / "build_info.inc").write_text(
        f'%define xos_build_id "{build_id}"\n%define xos_easter_eggs {eggs}\n')
    (BUILD / "build_info.hpp").write_text(
        f'#define XOS_RELEASE_VERSION "{read_release_version(ROOT / "VERSION")}"\n'
        f'#define XOS_START_RUNTIME {int(args.desktop_boot)}\n'
        f'#define XOS_BUILD_ID "{build_id}"\n#define XOS_EASTER_EGGS {eggs}\n#define XOS_CAPACITY_PROBE {int(args.capacity_probe)}\n#define XOS_CLOCK_IRQ_PROBE {int(args.clock_irq_probe)}\n#define XOS_VM1_PROBE {int(args.vm1_probe)}\n#define XOS_COW1_PROBE {int(args.cow1_probe)}\n#define XOS_COW_FORK {int(not args.eager_fork)}\n#define XOS_FILES_UNCERTAIN_PROBE {int(args.files_uncertain_probe)}\n'
        f'#define XOS_BLOCK_VIRTIO_INSTANCE {args.virtio_block_instance}u\n'
        f'#define XOS_BLOCK_NVME_INSTANCE {args.nvme_block_instance}u\n'
        f'#define XOS_DMA_IOMMU_REQUIRED {int(args.dma_remapping_required)}\n'
        f'#define XOS_DMA_TRUSTED_COMPATIBILITY {int(args.trusted_dma_without_remapping)}\n')
    commands = []

    def run(command):
        commands.append(command)
        subprocess.run(command, check=True)

    if catalog:
        (BUILD / xypm_catalog_binding['xypm_ghcr_catalog_header']).write_bytes(header(catalog).encode('utf-8'))
    user_artifacts = build_users(ROOT, BUILD, nasm, run, build_id, args.terminal_supervisor_probe,
                                 args.ncurses_supervisor_probe,
                                 glibc_files_death_probe=args.glibc_files_death_probe,
                                 files_uncertain_probe=args.files_uncertain_probe,
                                 files_private_storage_probe=args.files_private_storage_probe,
                                 files_private_client_probe=args.files_private_client_probe,
                                 pumpkin_durable_probe=args.pumpkin_durable_probe,
                                 pumpkin_anchored_probe=args.pumpkin_anchored_probe,
                                 pumpkin_native_login=args.pumpkin_native_login,
                                 pumpkin_user_login=args.pumpkin_user_login,
                                 pumpkin_deployment_realm=deployment.get("pumpkin_deployment_realm"),
                                 pumpkin_mobius=bool(desktop_metadata),
                                 pumpkin_mu1_session=args.pumpkin_mu1_session_elf is not None,
                                 pumpkin_user_resource=args.pumpkin_user_resource,
                                 pumpkin_named_resource_store=args.pumpkin_named_resource_store,
                                 pumpkin_provisioning_store=args.pumpkin_provisioning_store,
                                 pumpkin_catalog_fixture=bool(catalog_metadata),
                                 pumpkin_launch_probe=launch_probe,
                                 pumpkin_launch_storage_lease=args.pumpkin_launch_storage_lease,
                                 quiet_demos_on_launch=args.quiet_demos_on_launch,
                                 desktop_boot=args.desktop_boot,
                                 driver_dma_enabled=args.trusted_dma_without_remapping,
                                 driver_autostart=args.driver_autostart,
                                 net_dns_probe=args.net_dns_probe, net_static_profile=net_static_profile, net_dhcp_profile=net_dhcp_profile,
                                 dynamic_terminal_supervisor=terminal_binary,
                                 virtio_block_instance=args.virtio_block_instance,
                                 application_volume_start=args.application_volume_start,
                                 application_volume_blocks=args.application_volume_blocks,
                                 nvme_block_instance=args.nvme_block_instance,
                                 boot_image_probe=args.capacity_probe, xypm_ghcr_catalog=bool(catalog),
                                 **resource_options)
    if terminal_report is not None:
        verify_native_payload(terminal_report, BUILD / "sdk")
        if bind_supervisor(args.dynamic_terminal_supervisor, ROOT)[1] != terminal_metadata["dynamic_terminal_probe"]:
            raise ValueError("terminal supervisor binding changed during system build")
    user_programs = ("heartbeat", "spinner", "receiver", "sender", "probe", "quitter")
    header = ["#pragma once", "#include <xos/types.hpp>", "namespace xos::user_blobs {"]
    for name in user_programs:
        blob = BUILD / f"user_{name}.bin"
        run([nasm, "-f", "bin", "-Wall", "-Wno-reloc-abs-dword", "-Werror",
             str(ROOT / f"src/user/demo/{name}.asm"), "-o", str(blob)])
        data = blob.read_bytes()
        values = ", ".join(f"0x{value:02x}" for value in data)
        header.append(f"inline constexpr xos::u8 {name}[] = {{ {values} }};")
        header.append(f"inline constexpr xos::u32 {name}_size = {len(data)};")
    header.append("}")
    (BUILD / "user_blobs.hpp").write_text("\n".join(header) + "\n")

    objects = []
    # Select implemented backends explicitly; never compile every ISA/platform.
    cpp_sources = []
    for folder in ("core", "runtime", "arch/x86_64", "platform/pc"):
        cpp_sources.extend(sorted((ROOT / "src/kernel" / folder).glob("*.cpp")))
    cpp_sources.extend(sorted((ROOT / "src/shared/runtime").glob("*.cpp")))
    if args.clock_irq_probe:
        cpp_sources.append(ROOT / "tests/kernel/clock_irq_probe.cpp")
    for source in cpp_sources:
        object_name = str(source.relative_to(ROOT)).replace("\\", "_").replace("/", "_")
        obj = BUILD / (object_name + ".o")
        gpu_flags = ["-DXOS_VGPU_DMA_PAGE_LIMIT=" + str(args.gpu_dma_page_limit),
                     "-DXOS_VGPU_POLL_LIMIT=" + str(args.gpu_poll_limit)] if source.name == "virtio_gpu.cpp" else []
        run([tool("g++"), *COMMON_FLAGS, *X86_FLAGS, *gpu_flags,
             "-I", str(resource_include),
             "-I", str(ROOT / "src/kernel/include"), "-I", str(ROOT / "src/kernel"),
             "-I", str(ROOT / "src/shared/include"),
             "-I", str(source.parent),
             "-I", str(BUILD), "-ffile-prefix-map=" + str(ROOT) + "=.",
             "-c", str(source), "-o", str(obj)])
        objects.append(str(obj))
    entry = BUILD / "kernel_entry.o"
    # ELF entry uses deliberate PC-relative external references, resolved by ld.
    run([nasm, "-f", "elf64", "-g", "-F", "dwarf", "-Wall",
         "-Wno-reloc-rel-dword", "-Werror",
         str(ROOT / "src/kernel/arch/x86_64/entry.asm"), "-o", str(entry)])
    objects.insert(0, str(entry))
    interrupts = BUILD / "kernel_interrupts.o"
    run([nasm, "-f", "elf64", "-g", "-F", "dwarf", "-Wall",
         "-Wno-reloc-abs-qword", "-Wno-reloc-rel-dword", "-Werror",
         str(ROOT / "src/kernel/arch/x86_64/interrupts.asm"), "-o", str(interrupts)])
    objects.append(str(interrupts))
    trampoline = BUILD / "ap_trampoline.o"
    run([nasm, "-f", "elf64", "-g", "-F", "dwarf", "-Wall", "-Werror",
         str(ROOT / "src/kernel/arch/x86_64/ap_trampoline.asm"), "-o", str(trampoline)])
    objects.append(str(trampoline))
    if args.capacity_probe:
        probe = BUILD / "capacity_probe.asm"
        probe.write_text("section .rodata.capacity_probe align=4096\n"
                         "global capacity_probe_begin, capacity_probe_end\n"
                         f"capacity_probe_begin:\n times {args.capacity_probe_mib * 1024 * 1024} db 0xa5\ncapacity_probe_end:\n"
                         "section .note.GNU-stack noalloc noexec nowrite progbits\n")
        obj = BUILD / "capacity_probe.o"
        run([nasm, "-f", "elf64", str(probe), "-o", str(obj)])
        objects.append(str(obj))
    kernel = BUILD / "kernel.elf"
    run([tool("g++"), *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
         "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
         "-Wl,-Map," + str(BUILD / "kernel.map"),
         "-T", str(ROOT / "src/kernel/arch/x86_64/kernel.ld"), *objects,
         "-o", str(kernel)])
    if output([tool("nm"), "-u", str(kernel)]):
        raise SystemExit("Unresolved kernel symbols")
    run([tool("objcopy"), "-O", "binary", str(kernel), str(BUILD / "kernel.bin")])
    boot_kernel = BUILD / "kernel_boot.elf"
    run([tool("objcopy"), "--strip-debug", str(kernel), str(boot_kernel)])
    kernel_bytes = (BUILD / "kernel.bin").stat().st_size
    symbols = {}
    for line in output([tool("nm"), "-n", str(kernel)]).splitlines():
        fields = line.split()
        if len(fields) == 3:
            symbols[fields[2]] = int(fields[0], 16)
    if (symbols["kernel_start"] != TARGET["kernel_base"] or
            symbols["kernel_entry"] != TARGET["kernel_base"] or
            symbols["kernel_end"] >= TARGET["kernel_virtual_limit"] or
            not 1 <= boot_kernel.stat().st_size <= TARGET["iso_file_max_bytes"]):
        raise SystemExit("Kernel exceeds the BIOS ELF address or ISO extent format")
    layout = {
        "kernel_load_address": symbols["kernel_start"],
        "kernel_memory_end": symbols["kernel_end"],
        "kernel_rodata_start": symbols["rodata_start"],
        "kernel_data_start": symbols["data_start"],
        "kernel_bootstrap_tables": symbols["kernel_bootstrap_tables"],
        "kernel_elf_bytes": boot_kernel.stat().st_size,
        "kernel_file_bytes": kernel_bytes,
        "kernel_disk_sectors": (kernel_bytes + 511) // 512,
        "iso_file_max_bytes": TARGET["iso_file_max_bytes"],
    }
    (BUILD / "kernel_layout.inc").write_text("".join(
        f"%define {name} {value}\n" for name, value in layout.items()))
    for name in ("boot_sector", "stage_two"):
        run([
            # bin + ORG resolves absolute references for 16/32-bit mode transitions.
            nasm, "-f", "bin", "-Wall", "-Wno-reloc-abs-word",
            "-Wno-reloc-abs-dword", "-Werror",
            "-I", str(ROOT / "src/boot/x86") + "/",
            "-I", str(BUILD) + "/",
            "-l", str(BUILD / f"{name}.lst"),
            "-o", str(BUILD / f"{name}.bin"),
            str(ROOT / f"src/boot/x86/{name}.asm"),
        ])
    for name in ("boot_sector_iso", "kernel_loader_iso", "kernel_loader_iso_file",
                 "boot_sector_disk", "kernel_loader_disk"):
        run([
            nasm, "-f", "bin", "-Wall", "-Wno-reloc-abs-word",
            "-Wno-reloc-abs-dword", "-Werror",
            "-I", str(ROOT / "src/boot/x86") + "/",
            "-I", str(BUILD) + "/",
            "-l", str(BUILD / f"{name}.lst"),
            "-o", str(BUILD / f"{name}.bin"),
            str(ROOT / f"src/boot/x86/{name}.asm"),
        ])
    boot = (BUILD / "boot_sector.bin").read_bytes()
    if len(boot) != SECTOR_SIZE or boot[-2:] != b"\x55\xaa":
        raise SystemExit("Invalid boot sector size/signature")
    # Retained 16-bit exercise image: boot sector plus stage two only.
    stage = (BUILD / "stage_two.bin").read_bytes()
    if not 6 <= len(stage) <= STAGE_TWO_SECTORS * SECTOR_SIZE:
        raise SystemExit("stage_two must fit in the 16-sector window")
    if stage[0] != 0xeb or stage[2:6] != b"XOS2":
        raise SystemExit("Invalid stage_two entry/header")
    image = bytearray(IMAGE_SIZE)
    image[:SECTOR_SIZE] = boot
    image[SECTOR_SIZE:SECTOR_SIZE + len(stage)] = stage
    temporary = BUILD / "real_mode.img.tmp"
    temporary.write_bytes(image)
    temporary.replace(BUILD / "real_mode.img")
    empty = BUILD / "empty.bin"
    empty.write_bytes(b"")
    run([sys.executable, str(ROOT / "scripts/make_iso.py"),
         "--boot", str(BUILD / "boot_sector_iso.bin"),
         "--loader", str(BUILD / "kernel_loader_iso_file.bin"),
         "--kernel", str(empty),
         "--loader-slot", str(TARGET["iso_loader_slot_bytes"]),
         "--file", f"KERNEL.ELF={boot_kernel}",
         "--output", str(BUILD / "xos-install.iso")])
    for name, command in {
        "kernel_disassembly.log": [tool("objdump"), "-d", str(kernel)],
        "kernel_elf.log": [tool("readelf"), "-h", "-l", "-S", str(kernel)],
        "compiler_configuration.log": [tool("g++"), "-v"],
    }.items():
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, check=True)
        (BUILD / name).write_text(result.stdout)
    artifact_names = ["boot_sector.bin", "stage_two.bin", "kernel.elf", "kernel_boot.elf",
                      "resource_include/xos/resource_profile.h",
                      "kernel.bin", "boot_sector_iso.bin", "kernel_loader_iso.bin", "kernel_loader_iso_file.bin",
                      "boot_sector_disk.bin", "kernel_loader_disk.bin",
                      "xos-install.iso", "real_mode.img", *user_artifacts]
    artifact_names.extend(str(path.relative_to(BUILD)) for path in sorted((BUILD / "sdk").rglob("*"))
                          if path.is_file())
    catalog_artifacts = bind_xypm_catalog_artifact(args.xypm_ghcr_catalog, xypm_catalog_binding, BUILD)
    manifest = {
        "build_id": build_id,
        "resource_capacity": resource_policy,
        "storage_backend": storage_configuration,
        "driver_autostart": args.driver_autostart,
        "version": (ROOT / "VERSION").read_text().strip(), "source_sha256": source_digest,
        "vm1_probe": args.vm1_probe, "cow1_probe": args.cow1_probe, "cow_fork": not args.eager_fork,
        "capacity_probe": args.capacity_probe, "capacity_probe_mib": args.capacity_probe_mib,
        "boot_kernel": "kernel_boot.elf", "boot_kernel_iso_name": "KERNEL.ELF",
        "disk_boot_profile": "bios_edd_xosboot1",
        "terminal_supervisor_probe": args.terminal_supervisor_probe,
        "ncurses_supervisor_probe": args.ncurses_supervisor_probe,
        "glibc_files_death_probe": args.glibc_files_death_probe,
        "files_uncertain_probe": args.files_uncertain_probe,
        "files_private_storage_probe": args.files_private_storage_probe,
        "files_private_client_probe": args.files_private_client_probe,
        "pumpkin_durable_probe": args.pumpkin_durable_probe,
        **({"pumpkin_anchored_probe": True} if args.pumpkin_anchored_probe else {}),
        **({"pumpkin_native_login": True} if args.pumpkin_native_login else {}),
        **({"pumpkin_user_login": True, "pumpkin_operator_protocol": 2} if args.pumpkin_user_login else {}),
        **deployment, **desktop_metadata, **catalog_metadata, **launch_metadata, **terminal_metadata,
        **({"pumpkin_user_resource": True} if args.pumpkin_user_resource else {}),
        **({"desktop_boot": True} if args.desktop_boot else {}),
        **({"quiet_demos_on_launch": True} if args.quiet_demos_on_launch else {}),
        **({"pumpkin_named_resource_store": True} if args.pumpkin_named_resource_store else {}),
        **({"pumpkin_provisioning_store": 1} if args.pumpkin_provisioning_store else {}),
        "clock_irq_probe": args.clock_irq_probe, "virtio_gpu": gpu_config,
        **xypm_catalog_binding,
        "sources": source_hashes,
        "sdk_directories": [p.relative_to(BUILD / "sdk").as_posix()
                            for p in sorted((BUILD / "sdk").rglob("*")) if p.is_dir()],
        "tools": versions, "toolchain": LOCK, "configuration": TARGET, "commands": commands,
        "kernel_layout": layout, "symbols": {k: symbols[k] for k in (
            "kernel_entry", "kernel_main", "kernel_start", "kernel_end", "bss_start",
            "bss_end", "kernel_stack_bottom", "kernel_stack_top", "rodata_start", "data_start")},
        "artifacts": {
            **{name: {"bytes": (BUILD / name).stat().st_size,
                      "sha256": file_sha256(BUILD / name)} for name in artifact_names},
            **catalog_artifacts,
        },
    }
    (BUILD / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Built xos-install.iso + real_mode.img | {build_id} | kernel {kernel_bytes} bytes")


if __name__ == "__main__":
    main()
