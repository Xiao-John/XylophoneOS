# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the macOS CLI and its actual VZ-backed command channel."""

import hashlib
import os
from pathlib import Path
import re
import select
import stat
import subprocess
import time

from aarch64_native_smoke import require, sha256
from build_xew import host, root, system
from work_disk import transfer

probe = root / "tests/fixtures/xew/command_probe.cpp"
proof = b"written by XOS\n"
child_output = b"XEW_CHILD_PASS stdin=eof grant=denied create=denied image=denied files=ordinary\n"


def passed(report, name):
    report["checks"].append({"name": name, "status": "passed"})
    print(f"[xew] {name} PASS", flush=True)


def local_checks(env, scratch, report):
    source = scratch / "oversized"
    source.write_bytes(bytes(61441))
    link = scratch / "source_link"
    link.symlink_to(source)
    alias = scratch / "hardlink"
    os.link(source, alias)
    dangling = scratch / "dangling"
    dangling.symlink_to(scratch / "no_file")
    bad = [(2, "exec", name) for name in ("..", "/xew/demo", ".hidden", "a/b", "a\\b",
                                          "a.", "Xos00000.TMP", "a" * 97)]
    bad.extend([(2, "exec", "demo", "🪕" * 64), (2, "exec", "demo", *(["x"] * 64)),
                (2, "exec", "demo", *(["x" * 255] * 61)), (2, "ping", "extra"), (2, "attach"), (2, "attach", "extra"),
                (2, "import", source, "large"), (2, "import", scratch, "folder"),
                (1, "import", link, "link"), (1, "import", scratch / "missing", "missing")])
    bad.extend((1, "export", "demo", path) for path in (source, link, alias, dangling))
    for expected, *args in bad:
        p = subprocess.run([host, *args], env=env, capture_output=True, input=b"", timeout=5)
        require(p.returncode == expected and not p.stdout and p.stderr.startswith(b"xew: ")
                and not Path(env["XEW_INSTANCE"]).exists(), f"bad front-end validation: {args[0]} {p.returncode}")
    require(source.read_bytes() == bytes(61441) and alias.samefile(source) and link.is_symlink()
            and dangling.is_symlink() and not dangling.exists(), "export overwrote a destination")
    report["local_rejections"] = len(bad)
    passed(report, "command_validation_before_provisioning")


def verify_trace(trace, build_id, *, clean):
    ids = re.search(rb"pci=ecam esp=(\d+) work=(\d+) console=(\d+) socket=(\d+) dma=trusted", trace)
    require(ids and len(set(ids.groups())) == 4, f"wrong PCI inventory: {trace[-800:]!r}")
    require(re.findall(rb"event=created pid=\d+ name=(\w+)", trace) == [b"files", b"xew_agent", b"supervisor", b"console"],
            "unexpected bootstrap identities")
    for marker in (f"arch=aarch64 build={build_id}".encode(), b"event=ready count=4", b"result=ready stage=E04",
                   b"[process] event=started pid=5 parent=2"):
        require(marker in trace, f"missing command marker {marker!r}")
    require(all(marker not in trace for marker in (b"[panic]", b"xsh> ", b"result=failed", b"Welcome to Xshell")),
            "command guest started an interactive session or failed")
    require(re.findall(rb"xew: state=(\w+)", trace) == [b"starting", b"running", b"stopping", b"stopped"],
            "command VM lifecycle")
    if clean:
        require(b"event=reclaimed pid=5 pages=" in trace and b"mode=agent" in trace and
                b"reason=agent_stop sync=confirmed" in trace and b"sync=unconfirmed" not in trace,
                "missing reap or guest acknowledgment")
    else:
        require(b"sync=unconfirmed" in trace and b"sync=confirmed" not in trace, "false sync acknowledgment")
    return [int(v) for v in ids.groups()]


def interrupted(env):
    with subprocess.Popen([host, "exec", "spin"], env=env, stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        trace = bytearray()
        try:
            deadline = time.monotonic() + 20
            while b"event=started pid=5 parent=2" not in trace:
                require(time.monotonic() < deadline and process.poll() is None, "spin did not start")
                if select.select([process.stderr], [], [], 0.2)[0]:
                    trace.extend(os.read(process.stderr.fileno(), 65536))
                    require(len(trace) < 1 << 20, "unbounded command trace")
            process.terminate()
            stdout, rest = process.communicate(timeout=10)
            return subprocess.CompletedProcess(process.args, process.returncode, stdout, bytes(trace) + rest)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)


def commands(env, scratch, output, report):
    # Each row represents one real command VM, including guest failures.
    report["commands"] = []
    build_id = report["system"]["build_id"]
    other = scratch / "command first run"
    fresh = dict(env, XEW_INSTANCE=str(other))

    def run(name, *args, rc=0, stdout=b"", stderr=b"", trace=False, instance=env, stop=False):
        row = {"name": name, "status": "failed"}
        report["commands"].append(row)
        environment = dict(instance, XEW_TRACE="1" if trace else "0")
        start = time.monotonic()
        p = interrupted(environment) if stop else subprocess.run(
            [host, *args], env=environment, input=b"not guest stdin", capture_output=True, timeout=70)
        row.update(exit=p.returncode, elapsed_ms=round((time.monotonic() - start) * 1000),
                   stdout_bytes=len(p.stdout), stderr_bytes=len(p.stderr),
                   stdout_sha256=hashlib.sha256(p.stdout).hexdigest())
        if trace:
            row["trace"] = name + "_serial.log"
            (output / row["trace"]).write_bytes(p.stderr)
            row["pci_instances"] = verify_trace(p.stderr, build_id, clean=rc == 0)
        else:
            row["stderr_sha256"] = hashlib.sha256(p.stderr).hexdigest()
        require(p.returncode == rc and p.stdout == stdout and
                (stderr in p.stderr if trace else p.stderr == stderr),
                f"{name} rc={p.returncode} stdout={p.stdout[:160]!r} stderr={p.stderr[-450:]!r}")
        row["status"] = "passed"
        print(f"[xew] {name} exit={rc} PASS", flush=True)

    run("quiet_first_command", "ping", stdout=b"pong\n", instance=fresh)
    expected = (f"profile=apple_vz_aarch64_v1 isa=aarch64 protocol=XEW1 build={build_id} "
                "capabilities=ping,query,exec,import,export,shutdown,console,stdin max_file=61440 max_stdin=61440\n").encode()
    run("query_profile", "query", stdout=expected)
    run("template_hello", "exec", "hello", stdout=b"hello from file\n")
    run("argv_and_exit", "exec", "demo", "a b", "", "中文🪕", rc=42,
        stdout=("[demo] bss=zero data=valid argc=4\narg[0]=demo\narg[1]=a b\narg[2]=\narg[3]=中文🪕\n").encode(),
        stderr=b"[demo] stderr=valid\n[demo] handles=checked create=denied\n")
    run("missing_program", "exec", "missing", rc=127, stderr=b"xew: agent launch_failed\n")
    passed(report, "agent_identity_argv_streams_and_exit")
    run("import_probe", "import", output / "command.elf", "probe")
    run("execute_probe", "exec", "probe", "normal", trace=True, stdout=child_output)
    target = scratch / "proof from command"
    run("export_proof", "export", "proof.txt", target)
    require(target.read_bytes() == proof and stat.S_IMODE(target.stat().st_mode) == 0o600,
            "wrong command proof or permissions")
    binary = bytes(range(256)) * 96
    run("back_pressure", "exec", "probe", "streams", rc=249, stdout=binary,
        stderr=binary + b"xew: guest pid=5 exit_code=-7\n")
    run("output_limit", "exec", "probe", "overflow", rc=125, stderr=b"xew: agent output_limit\n")
    run("import_fault", "import", system / "user_fault.elf", "fault")
    run("guest_fault", "exec", "fault", rc=126, stdout=b"[fault] testing protected memory\n",
        stderr=b"xew: guest pid=5 outcome=faulted code=0\n")
    passed(report, "sdk_child_authority_eof_reap_back_pressure_and_fault")
    for suffix, data in (("limit", bytes(range(256)) * 240), ("empty", b"")):
        source, target = scratch / ("in_" + suffix), scratch / ("out_" + suffix)
        source.write_bytes(data)
        run("import_" + suffix, "import", source, "roundtrip.bin")
        run("export_" + suffix, "export", "roundtrip.bin", target)
        require(target.read_bytes() == data, f"wrong {suffix} file")
        report[suffix + "_file_sha256"] = sha256(target)
    absent = scratch / "missing_copy"
    run("export_missing", "export", "missing", absent, rc=125, stderr=b"xew: agent disk_io\n")
    require(not absent.exists(), "failed export published a file")
    passed(report, "binary_limit_empty_replace_and_absent_export")
    run("import_spin", "import", system / "user_spin.elf", "spin")
    run("running_sigterm", rc=143, trace=True, stop=True, stderr=b"reason=forced_stop sync=unconfirmed")
    run("process_timeout", "exec", "spin", rc=125, trace=True, stderr=b"xew: timeout guest process")
    run("reopen_after_interrupt", "ping", stdout=b"pong\n")
    passed(report, "running_sigterm_deadline_and_reopen")
    # This is an offline fixture on a separate, stopped first-run disk.
    disk = other / "work.img"
    for directory in ("/var", "/var/lib", "/var/lib/xypm"):
        transfer(disk, "mkdir", directory)
    transfer(disk, "import", "/var/lib/xypm/transaction", scratch / "in_limit")
    for op, args in (("exec", ["demo"]), ("exec", ["-i", "demo"]), ("import", [scratch / "in_empty", "demo"]),
                     ("export", ["demo", absent])):
        run("recovery_" + ("stdin" if args[0] == "-i" else op), op, *args, rc=125,
            stderr=b"xew: agent recovery_required\n", instance=fresh)
    require(not absent.exists(), "recovery gate exported a file")
    saved = scratch / "saved_demo"
    transfer(disk, "export", "/xew/demo", saved)
    require(sha256(saved) == sha256(system / "user_demo.elf"), "recovery gate overwrote program")
    passed(report, "xypm_recovery_blocks_launch_and_transfers")
