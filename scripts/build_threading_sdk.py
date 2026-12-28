# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the separate E13-T SDK from a verified multithread newlib prefix.

Experimental until threading_pthread_smoke.py and threading_cpp_smoke.py pass.
The ordinary build/sdk and published SDKs are never overwritten.
"""
import argparse
import hashlib
import json
import os
import shlex
from resource_capacity_manifest import resource_capacity_manifest_entry, write_resource_profile
from pathlib import Path
import shutil
import subprocess
from ipc_v1_manifest import ipc_v1_manifest_entry
from ipc_endpoint_manifest import ipc_endpoint_manifest_entry
from observation_manifest import observation_manifest_entry
from interactium_manifest import interactium_manifest_entry
from device_manifest import device_manifest_entry
from pcm_manifest import pcm_manifest_entry
from archive_provenance import capture_build, copy_archive_provenance
from archive_member_map import verify_bundle

ROOT = Path(__file__).resolve().parents[1]

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def tree_fingerprint(root):
    entries = {}
    for path in sorted(root.rglob('*')):
        relative = str(path.relative_to(root))
        if path.is_symlink():
            entries[relative] = 'symlink:' + os.readlink(path)
        elif path.is_file():
            entries[relative] = sha(path)
    return {'files': len(entries), 'sha256': hashlib.sha256(json.dumps(entries, sort_keys=True).encode()).hexdigest()}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--newlib-prefix', required=True, type=Path)
    parser.add_argument('--gcc-source', type=Path)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/threading_sdk')
    parser.add_argument('--logs-dir', type=Path, default=ROOT / 'build/threading_sdk_logs')
    parser.add_argument('--cpp-work-dir', type=Path, default=ROOT / '.cache/xos_seed/threading_cpp')
    parser.add_argument('--gcc-objdir', type=Path, help='completed cross-GCC gcc object directory')
    parser.add_argument('--resume-cpp', action='store_true', help='reuse an existing private C++ work directory')
    parser.add_argument('--cpp', action='store_true')
    parser.add_argument('--jobs', type=int, default=8, help='positive parallel build job count (default: 8)')
    parser.add_argument('--descriptor-capacity', type=int,
                        help='compile and export a matching 32..512 FD profile (multiple of 32)')
    parser.add_argument('--files-handle-capacity', type=int,
                        help='select 32..512 Files handles per session (default matches FD capacity)')
    parser.add_argument('--files-object-capacity', type=int,
                        help='select 32..512 global Files objects and FatFs locks')
    parser.add_argument('--files-description-capacity', type=int,
                        help='select 32..2048 global Files open descriptions (default is FD capacity times four)')
    parser.add_argument('--vma-anonymous-capacity', type=int)
    parser.add_argument('--vma-other-capacity', type=int)
    args = parser.parse_args()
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
    if args.resume_cpp and not args.cpp:
        parser.error('--resume-cpp requires --cpp')
    if args.cpp_work_dir != ROOT / '.cache/xos_seed/threading_cpp' and args.cpp_work_dir.exists() and not args.resume_cpp:
        parser.error('a custom --cpp-work-dir must not already exist')
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    prefix = args.newlib_prefix.resolve()
    if args.cpp and args.gcc_source is None:
        parser.error('--gcc-source is required with --cpp')
    gcc = args.gcc_source.resolve(strict=True) if args.gcc_source else None
    if gcc is not None and (gcc / 'gcc/BASE-VER').read_text().strip() != '16.2.0':
        raise SystemExit('The threading runtime requires the frozen GCC 16.2.0 source')
    verified_newlib = json.loads((prefix.parent / 'receipt.json').read_text())
    for name in ['libc.a', 'libm.a']:
        if verified_newlib['artifacts']['x86_64-elf/lib/' + name] != sha(prefix / 'x86_64-elf/lib' / name):
            raise SystemExit('newlib archive differs from its build receipt')
    owned_inputs = [*sorted((ROOT / 'src/shared/include').rglob('*.hpp')),
                    *sorted((ROOT / 'src/shared/include').rglob('*.h')),
                    *sorted((ROOT / 'src/user').rglob('*.hpp')),
                    *sorted((ROOT / 'src/user/include').rglob('*.h')),
                    *sorted((ROOT / 'src/user/threading/include').rglob('*.h')),
                    *sorted((ROOT / 'src/user').rglob('*.cpp')),
                    ROOT / 'scripts/build_threading_sdk.py', ROOT / 'scripts/resource_capacity_manifest.py', ROOT / 'scripts/build_threading_newlib.py',
                    ROOT / 'scripts/newlib_patches.py',
                    ROOT / 'scripts/newlib_source.py', ROOT / 'scripts/host_archive.py',
                    ROOT / 'src/ports/newlib/source_lock.json',
                    ROOT / 'scripts/archive_provenance.py', ROOT / 'scripts/archive_member_map.py',
                    *sorted((ROOT / 'src/ports/newlib/patches').glob('*.patch')),
                    ROOT / 'scripts/build.py', ROOT / 'scripts/toolchain.py', ROOT / 'scripts/user_build.py',
                    ROOT / 'scripts/ipc_v1_manifest.py', ROOT / 'scripts/device_manifest.py',
                    ROOT / 'scripts/observation_manifest.py',
                    ROOT / 'scripts/interactium_manifest.py',
                    ROOT / 'src/ports/gcc/patches/0008-xos-thread-clock-boundary.patch',
                    ROOT / 'src/user/threading/compile.py', ROOT / 'src/user/arch/x86_64/user.ld',
                    ROOT / 'src/user/arch/x86_64/start.asm']
    initial_inputs = {str(p.relative_to(ROOT)): sha(p) for p in owned_inputs}
    chrono_source = gcc / 'libstdc++-v3/src/c++11/chrono.cc' if args.cpp else None
    if args.cpp and '__XOS_NO_WALL_CLOCK__' not in chrono_source.read_text():
        subprocess.run(['patch', '-p1', '-i', str(ROOT / 'src/ports/gcc/patches/0008-xos-thread-clock-boundary.patch')], cwd=gcc, check=True)
    gcc_tree_before = tree_fingerprint(gcc) if args.cpp else None
    if args.output.is_symlink():
        raise SystemExit('Refusing a symlinked SDK output directory')
    output = args.output.resolve()
    if output != ROOT / 'build' and ROOT / 'build' not in output.parents:
        raise SystemExit('output directory must be build/ or one of its subdirectories')
    if output.is_symlink():
        raise SystemExit('Refusing a symlinked SDK output directory')
    output.mkdir(parents=True, exist_ok=True)
    build_id = hashlib.sha256(json.dumps({'inputs': initial_inputs,
        'newlib': sha(prefix.parent / 'receipt.json'), 'gcc': gcc_tree_before}, sort_keys=True).encode()).hexdigest()
    capture = capture_build(output, build_id, 'xos-source-declarations')
    archive_manifests = {}
    logs = args.logs_dir.resolve()
    if logs != ROOT / 'build' and ROOT / 'build' not in logs.parents:
        raise SystemExit('logs directory must be build/ or one of its subdirectories')
    logs.mkdir(parents=True, exist_ok=True)
    commands = []
    def run(command, name, cwd=None, env=None):
        commands.append([str(s) for s in command])
        with (logs / name).open('w') as log:
            subprocess.run(command, cwd=cwd, env=env, check=True, stdout=log, stderr=subprocess.STDOUT)
    def configure_command(script, *arguments):
        command = [str(script), *arguments]
        if os.name == 'nt':
            bash = shutil.which('bash')
            cygpath = shutil.which('cygpath')
            if not bash or not cygpath:
                raise SystemExit('MSYS Bash and cygpath are required to run GCC configure scripts on Windows')
            def posix_path(value):
                return subprocess.check_output([cygpath, '-u', str(value)], text=True).strip()
            command = [bash, posix_path(script), *arguments]
            for index, argument in enumerate(command):
                for option in ('--prefix=', '--with-gxx-include-dir='):
                    if argument.startswith(option):
                        command[index] = option + posix_path(argument[len(option):])
                        break
        return command
    cross = shutil.which('x86_64-elf-g++')
    assert subprocess.check_output([cross, '-dumpfullversion'], text=True).strip() == '16.2.0'
    newlib = prefix / 'x86_64-elf'
    config = (newlib / 'include/newlib.h').read_text()
    if '#define _RETARGETABLE_LOCKING 1' not in config:
        raise SystemExit('The supplied newlib is not configured for retargetable locking')
    for folder in ['include', 'lib']:
        (output / folder).mkdir(exist_ok=True)
    shutil.copytree(newlib / 'include', output / 'include', dirs_exist_ok=True)
    from newlib_patches import apply_patches
    apply_patches(output / 'include', headers=True)
    for name in ['libc.a', 'libm.a']:
        shutil.copyfile(newlib / 'lib' / name, output / 'lib' / name)
        captured = newlib / 'lib' / (name + '.member_manifest.json')
        if not captured.is_file():
            raise SystemExit('newlib requires a build-produced member manifest; rebuild it with the current builder')
        copied = copy_archive_provenance(captured, prefix.parent, output / 'lib' / name, output)
        archive_manifests[copied.relative_to(output).as_posix()] = sha(copied)
    for folder in ['src/shared/include/xos', 'src/user/include/xos']:
        shutil.copytree(ROOT / folder, output / 'include/xos', dirs_exist_ok=True)
    write_resource_profile(output / 'include', **resource_options)
    for header in (ROOT / 'src/user/include').glob('*.h'):
        shutil.copyfile(header, output / 'include' / header.name)
    shutil.copytree(ROOT / 'src/user/include/sys', output / 'include/sys', dirs_exist_ok=True)
    shutil.copytree(ROOT / 'src/user/threading/include', output / 'include', dirs_exist_ok=True)
    with (output / 'include/newlib.h').open('a') as header:
        header.write('\n/* XOS E13-T profile: matching archives use __getreent. */\n#define __DYNAMIC_REENT__ 1\n')
    with (output / 'include/time.h').open('a') as header:
        header.write('\n#ifndef CLOCK_MONOTONIC\n#define CLOCK_MONOTONIC 4\n#endif\n'
                     '#ifndef CLOCK_PROCESS_CPUTIME_ID\n#define CLOCK_PROCESS_CPUTIME_ID 2\n#endif\n'
                     '#ifndef CLOCK_THREAD_CPUTIME_ID\n#define CLOCK_THREAD_CPUTIME_ID 3\n#endif\n'
                     '#ifdef __cplusplus\nextern "C" {\n#endif\n'
                     'int clock_gettime(clockid_t, struct timespec*);\n'
                     'int clock_getres(clockid_t, struct timespec*);\n'
                     'int clock_settime(clockid_t, const struct timespec*);\n'
                     'int clock_nanosleep(clockid_t, int, const struct timespec*, struct timespec*);\n'
                     'int nanosleep(const struct timespec*, struct timespec*);\n'
                     '#ifdef __cplusplus\n}\n#endif\n')
    shutil.copyfile(ROOT / 'src/user/threading/compile.py', output / 'compile.py')
    shutil.copyfile(ROOT / 'src/user/arch/x86_64/user.ld', output / 'user.ld')
    with (output / 'user.ld').open('a') as linker:
        linker.write('\nASSERT(__xos_image_end <= 0x5fe00000, "thread profile image overlaps reserved arena")\n')
    for name in ['LICENSE', 'NOTICE']:
        shutil.copyfile(ROOT / name, output / name)
    shutil.copytree(ROOT / 'licenses', output / 'licenses', dirs_exist_ok=True)
    shutil.copyfile(ROOT / 'src/third_party/newlib/COPYING.NEWLIB', output / 'COPYING.NEWLIB')
    run(['nasm', '-f', 'elf64', '-g', '-F', 'dwarf', '-DXOS_POSIX_MAIN=1',
         str(ROOT / 'src/user/arch/x86_64/start.asm'), '-o', str(output / 'crt0_posix.o')], 'crt.log')
    objects = output / 'objects'
    objects.mkdir(exist_ok=True)
    sdk_tools = ROOT / '.cache/xos_seed/threading_sdk_tools'
    sdk_tools.mkdir(exist_ok=True, parents=True)
    for name in ['as', 'ld']:
        if not (sdk_tools / name).exists():
            (sdk_tools / name).symlink_to(shutil.which('x86_64-elf-' + name))
    flags = ['-B' + str(sdk_tools) + '/', '-std=c++20' , '-O2', '-g', '-ffreestanding', '-fno-rtti', '-fno-stack-protector',
             '-fno-pic', '-fno-pie', '-mno-red-zone', '-march=x86-64', '-mcmodel=small',
             '-ftls-model=local-exec', '-DXOS_THREADED_RUNTIME', '-nostdinc++',
             '-I' + str(output / 'include'), '-I' + str(ROOT / 'src/user/threading')]
    sources = [*sorted(p for p in (ROOT / 'src/user/libc').glob('*.cpp')
                        if p.name not in ('pthread_single.cpp', 'posix_clock.cpp')),
               ROOT / 'src/user/sdk/file_client.cpp', ROOT / 'src/user/sdk/text.cpp',
               ROOT / 'src/user/sdk/terminal_client.cpp', ROOT / 'src/user/sdk/launch_control.cpp',
               ROOT / 'src/user/sdk/mixed_wait.cpp',
               *sorted((ROOT / 'src/user/observation').glob('*.cpp')),
               ROOT / 'src/user/arch/x86_64/syscall.cpp', ROOT / 'src/user/arch/x86_64/tls.cpp',
               ROOT / 'src/shared/runtime/memory.cpp',
               *sorted((ROOT / 'src/user/loader').glob('*.cpp')),
               ROOT / 'src/user/loader/dynamic/generation.cpp',
               ROOT / 'src/user/loader/dynamic/identity.cpp',
               *sorted((ROOT / 'src/user/threading').glob('*.cpp')),
               ROOT / 'src/user/arch/x86_64/thread_context.cpp',
               ROOT / 'src/user/arch/x86_64/thread_core.cpp']
    compiled = []
    for source in sources:
        target = objects / (str(source.relative_to(ROOT)).replace('/', '_') + '.o')
        target.parent.mkdir(parents=True, exist_ok=True)
        exceptions = ['-fexceptions', '-funwind-tables'] if args.cpp else ['-fno-exceptions']
        extra = exceptions if source.name == 'pthread.cpp' else ['-fno-exceptions']
        run([*capture.launcher(), cross, *flags, *extra, '-c', str(source), '-o', str(target)], source.stem + '.log')
        compiled.append(target)
    archive = output / 'lib/libxos.a'
    if archive.exists():
        archive.unlink()
    run(['x86_64-elf-ar', 'rcsD', str(archive), *map(str, compiled)], 'archive.log')
    captured = capture.archive(archive)
    archive_manifests[captured.relative_to(output).as_posix()] = sha(captured)
    # Keep the C++ configuration in a private, separate target runtime build.
    if args.cpp:
        work = args.cpp_work_dir.resolve()
        if work == ROOT or work.is_relative_to(ROOT / 'src') or work.is_relative_to(ROOT / 'localpilot'):
            raise SystemExit('C++ build directory must not be a source directory')
        build = work / 'libstdcxx_build'
        (work / 'libgcc').mkdir(parents=True, exist_ok=True)
        shutil.copyfile(gcc / 'libgcc/gthr-posix.h', work / 'libgcc/gthr-default.h')
        build.mkdir(exist_ok=True)
        gcc_capture = capture_build(work, build_id, 'gcc-runtime-mixed-source-declarations')
        env = os.environ.copy()
        env.pop('COMPILER_PATH', None)  # Host configure helpers use the native linker.
        target_tools = work / 'target_tools'
        target_tools.mkdir(exist_ok=True)
        for name in ['as', 'ld']:
            if not (target_tools / name).exists():
                (target_tools / name).symlink_to(shutil.which('x86_64-elf-' + name))
        binutils = str(target_tools.resolve()) + '/'
        if os.name == 'nt':
            binutils = subprocess.check_output([shutil.which('cygpath'), '-u', binutils], text=True).strip() + '/'
        include_dir = str(output / 'include')
        if os.name == 'nt':
            include_dir = subprocess.check_output([shutil.which('cygpath'), '-u', include_dir], text=True).strip()
        env.update(CC=shlex.join([*gcc_capture.launcher(), 'x86_64-elf-gcc', '-B' + binutils]),
                   CXX=shlex.join([*gcc_capture.launcher(), 'x86_64-elf-g++', '-B' + binutils]),
                   AR='x86_64-elf-ar', RANLIB='x86_64-elf-ranlib',
                   CFLAGS='-O2 -g -mno-red-zone -DXOS_THREADED_RUNTIME -I' + include_dir,
                   CXXFLAGS='-O2 -g -mno-red-zone -fno-pie -fno-pic -DXOS_THREADED_RUNTIME -D__XOS_NO_WALL_CLOCK__ -I' + include_dir,
                   gcc_cv_target_thread_file='posix', ac_cv_func_fcntl='yes', ac_cv_func_getexecname='no', ac_cv_func___cxa_thread_atexit='yes')
        run(configure_command(gcc / 'libstdc++-v3/configure', '--host=x86_64-elf',
             '--prefix=' + str(output / 'cpp'), '--with-gxx-include-dir=' + str(output / 'cpp/include'),
             '--disable-multilib', '--disable-shared', '--disable-nls', '--with-newlib',
             '--disable-libstdcxx-pch', '--enable-libstdcxx-threads=yes',
             '--disable-libstdcxx-backtrace', '--disable-libstdcxx-filesystem-ts'),
            'cpp_configure.log', cwd=build, env=env)
        # Bare-metal newlib defaults do not discover XOS-provided functions.
        # These are actual SDK implementations, qualified by the guest gates.
        feature_defines = ['HAVE_SYS_TIME_H', 'HAVE___CXA_THREAD_ATEXIT', '_GLIBCXX_USE_CLOCK_MONOTONIC', '_GLIBCXX_USE_NANOSLEEP']
        config_path = build / 'config.h'
        config_text = config_path.read_text()
        for define in feature_defines:
            config_text = config_text.replace('/* #undef ' + define + ' */', '#define ' + define + ' 1')
        config_path.write_text(config_text)
        # include/c++config.h must reflect the same feature configuration.
        generated = build / 'include/x86_64-elf/bits/c++config.h'
        if generated.exists():
            generated.unlink()
        feature_stamp = build / '.xos_features_sha256'
        feature_sha = hashlib.sha256((config_text + env['CXXFLAGS'] + chrono_source.read_text()).encode()).hexdigest()
        if not feature_stamp.exists() or feature_stamp.read_text() != feature_sha:
            run(['make', 'clean'], 'cpp_clean_config_change.log', cwd=build, env=env)
            feature_stamp.write_text(feature_sha)
        # GCC's optional libstdc++exp aggregate archive makes GNU libtool pass
        # absolute MSYS paths to ar as member names. Skip that unused extension
        # library; Qt and the SDK link the standard and support runtimes below.
        src_makefile = build / 'src/Makefile'
        src_make = src_makefile.read_text()
        experimental_subdir = '$(filesystem_dir) $(backtrace_dir) $(experimental_dir)'
        if experimental_subdir not in src_make:
            raise SystemExit('libstdc++ src Makefile no longer has the expected subdirectory list')
        src_makefile.write_text(src_make.replace(
            experimental_subdir, '$(filesystem_dir) $(backtrace_dir)', 1))
        # Keep libtool's intermediate archive extraction on the MSYS ar. The
        # native target ar is still used for the final XOS runtime archives.
        run(['make', '-j' + str(args.jobs), 'AR=ar', 'RANLIB=ranlib'],
            'cpp_make.log', cwd=build, env=env)
        feature_stamp.write_text(feature_sha)
        run(['make', 'install', 'AR=ar', 'RANLIB=ranlib'],
            'cpp_install.log', cwd=build, env=env)
        compiler_build = work / 'gcc'
        compiler_build.mkdir(exist_ok=True)
        native = os.environ.copy()
        native.pop('COMPILER_PATH', None)
        # Generate the target configuration headers required by libgcc.  The
        # standalone libgcc build includes tm.h from gcc_objdir; generating
        # only tconfig.h leaves unwind-dw2.c and emutls.c unable to compile.
        # Keep the generated headers in this private objdir rather than
        # modifying the checked-out GCC source tree.
        # Reuse the headers produced by the already-built cross compiler when
        # available.  Re-running GCC's generator makefiles in this small
        # directory pulls in build-tree libiberty targets that are not part of
        # the SDK and fails before producing the headers.
        generated_gcc = args.gcc_objdir.resolve(strict=True) if args.gcc_objdir else ROOT / 'build/qt_enabled/gcc_build/gcc'
        required_gcc_headers = ('tm.h', 'tm_p.h', 'tconfig.h', 'libgcc.mvars')
        if not all((generated_gcc / name).is_file() for name in required_gcc_headers):
            run(configure_command(gcc / 'gcc/configure', '--target=x86_64-elf', '--disable-multilib',
                 '--disable-nls', '--enable-languages=c,c++', '--enable-threads=posix'),
                'gcc_headers_configure.log', cwd=compiler_build, env=native)
        for header in ('tm.h', 'tm_p.h', 'tconfig.h'):
            source_header = generated_gcc / header
            if source_header.is_file():
                shutil.copyfile(source_header, compiler_build / header)
        mvars = compiler_build / 'libgcc.mvars'
        source_mvars = generated_gcc / 'libgcc.mvars'
        if source_mvars.is_file():
            shutil.copyfile(source_mvars, mvars)
        else:
            # This fallback is only needed when no completed cross-GCC build
            # is available; avoid rebuilding generator programs on MSYS.
            run(['make', '-o', 'specs', '-o', 'xgcc', '-o', 'xgcc.exe',
                 'libgcc.mvars', 'tm.h', 'tm_p.h', 'tconfig.h'],
                'gcc_headers_make.log', cwd=compiler_build, env=native)
        for header in ('tm.h', 'tm_p.h', 'tconfig.h'):
            path = compiler_build / header
            if not path.is_file():
                raise SystemExit(f'GCC target configuration header was not generated: {path}')
        plugin = Path(subprocess.check_output([cross, '-print-file-name=plugin'], text=True).strip()) / 'include'
        for header in plugin.rglob('*'):
            target = compiler_build / header.relative_to(plugin)
            if header.is_file() and not target.exists():
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(header, target)
        unwind_build = work / 'libgcc_build'
        unwind_build.mkdir(exist_ok=True)
        run(configure_command(gcc / 'libgcc/configure', '--host=x86_64-elf', '--disable-shared',
             '--disable-gcov', '--prefix=' + str(output / 'cpp')),
            'libgcc_configure.log', cwd=unwind_build, env=env)
        members = ['unwind-dw2.o', 'unwind-dw2-fde.o', 'unwind-sjlj.o', 'unwind-c.o', 'emutls.o']
        run(['make', '-j' + str(args.jobs), 'gcc_objdir=' + str(compiler_build), 'libgcc.a', *members],
            'libgcc_make.log', cwd=unwind_build, env=env)
        libgcc = output / 'cpp/lib/libgcc.a'
        original_name = subprocess.check_output([cross, '-print-libgcc-file-name'], text=True).strip()
        if os.name == 'nt':
            original_name = subprocess.check_output(
                [shutil.which('cygpath'), '-w', original_name], text=True).strip()
        original = Path(original_name)
        shutil.copyfile(unwind_build / 'libgcc.a', libgcc)
        run(['x86_64-elf-ar', 'rcsD', str(libgcc), *[str(unwind_build / name) for name in members]], 'libgcc_archive.log')
        for built_archive in sorted((output / 'cpp').rglob('*.a')):
            captured = gcc_capture.archive(built_archive)
            copied = copy_archive_provenance(captured, work, built_archive, output)
            archive_manifests[copied.relative_to(output).as_posix()] = sha(copied)
        for name in ['COPYING3', 'COPYING.RUNTIME']:
            shutil.copyfile(gcc / name, output / 'licenses' / ('gcc-' + name))
    final_inputs = {str(p.relative_to(ROOT)): sha(p) for p in owned_inputs}
    gcc_tree_after = tree_fingerprint(gcc) if args.cpp else None
    if args.cpp and gcc_tree_before != gcc_tree_after:
        raise SystemExit('GCC source tree changed during the runtime build')
    if final_inputs != initial_inputs:
        raise SystemExit('SDK inputs changed during the build; retry with a stable source snapshot')
    system_manifest = ROOT / 'build/manifest.json'
    build_id = (json.loads(system_manifest.read_text())['build_id']
                if system_manifest.is_file() else '')
    receipt = {'profile': 'xos-threading-v1-experimental', 'abi': 1, 'thread_abi': 1,
               'target': 'x86_64-elf', 'build_id': build_id,
               'process_exit_cleanup': {'syscall': 51, 'mode': 1, 'request_version': 1,
                                        'deadline_max_ns': 30000000000, 'guest_qualification': 'not_run'},
               'archive_provenance': {'version': 1, 'manifests': archive_manifests, 'legacy_archives': {}},
               'vm_extensions': {'version': 1, 'syscall': 67, 'status': 'implemented_unqualified'},
               'execution_domain': {'version': 1, 'syscall': 128, 'profile': 1,
                                    'frames': {'query_operation': 21, 'information_version': 4,
                                               'information_bytes': 128, 'state_version': 1,
                                               'state_bytes': 768, 'state_alignment': 16,
                                               'operations': [22, 23], 'fxsave_bytes': 512,
                                               'mxcsr_mask': 65471},
                                    'interrupts': {'query_operation': 24, 'information_version': 5,
                                                   'information_bytes': 144, 'event_version': 2,
                                                   'event_bytes': 144, 'operations': [25, 26],
                                                   'interrupts_per_context': 1},
                                    'deadlines': {'query_operation': 27, 'information_version': 6,
                                                  'information_bytes': 160, 'operations': [28],
                                                  'event_kind': 3, 'deadline_clock': 'monotonic_ns'},
                                    'updates': {'query_operation': 29, 'information_version': 7,
                                                'information_bytes': 176, 'operations': [30],
                                                'update_seed_bytes': 48, 'queues_per_update': 2},
                                    'shared_pages': {'query_operation': 31, 'information_version': 8,
                                                     'information_bytes': 192, 'operations': [32, 33, 34],
                                                     'page_bytes': 4096, 'view_flags': 1},
                                    'processes': {'query_operation': 35, 'information_version': 9,
                                                  'information_bytes': 208, 'operations': [36, 37],
                                                  'bind_process_child': 2, 'clone_batch_pages': 16, 'status_bytes': 48},
                                    'images': {'query_operation': 38, 'information_version': 10,
                                               'information_bytes': 224, 'operations': [39],
                                               'bind_image': 4, 'entry_bytes': 24},
                                    'process_views': {'query_operation': 40, 'information_version': 11,
                                                      'information_bytes': 240, 'operations': [41],
                                                      'view_batch_pages': 16, 'stack_alignment': 16},
                                    'guest_qualification': 'not_run'},
               'thread_extensions': {'join_options': {'version': 1, 'syscall': 44, 'size': 32,
                                                        'third_argument': 'options_pointer'},
                                     'target_cpu_time': {'version': 1, 'syscall': 41, 'mode': 1, 'size': 56},
                                     'guest_qualification': 'not_run'},
               'cpu_time': {'version': 1, 'syscall': 89, 'status': 'implemented_unqualified',
                            'unit': 'nanoseconds', 'scope': ['process', 'current_thread', 'waited_children']},
               'display_extensions': {'version': 1, 'syscalls': [65, 66], 'pixel_format': 'XRGB8888', 'surface_count': 1},
               'interactium': interactium_manifest_entry(),
               'ipc_v1': ipc_v1_manifest_entry(),
               'ipc_endpoint': ipc_endpoint_manifest_entry(),
               'observation': observation_manifest_entry(),
               'device_authorization': device_manifest_entry(),
               'pcm_output': pcm_manifest_entry(),
               'network_service': {'wire_version': 2, 'server_selection': 'verified_service_pid',
                                   'guest_qualification': 'not_run'},
               'file_identity': {'version': 1, 'wire_version': 2, 'status': 'implemented_unverified',
                                 'cwd_operations': [26, 27, 28], 'directory_flag': 1024, 'pin_flag': 2048,
                                 'list_identity_flag': 4096, 'list_identity_record_bytes': 13,
                                 'rename_noreplace_operation': 45,
                                 'positioned_operations': [30, 31], 'positioned_preserves_offset': True},
               'file_storage_observation': {'wire_version': 2, 'operation': 35, 'version': 1,
                                            'snapshot_bytes': 128, 'read_only': True,
                                            'authority': 'bootstrap_files_pair', 'guest_qualification': 'not_run'},
               'resource_capacity': resource_policy,
               'process_extensions': {'syscalls': [*range(54,62),80,81,82], 'file_operations': list(range(20, 32)),
                   'thread_pointer': {'syscall': 35, 'current_thread_mode': 1, 'guest_qualification': 'not_run'},
                   'startup_versions': [1,2,3], 'exec_image_abi': 3, 'exec_marker': '.xos.exec',
                   'fork_supported': False, 'exec_supported': False, 'fd_count': resource_policy['descriptors'],
                   'pipe_atomic_bytes': 4096, 'pipe_wait_write_minimum': True,
                   'pipe_wait_deadline': 'implemented_unqualified',
                   'pipe_status_query': {'syscall': 54, 'mode': 1 << 63, 'version': 1,
                                         'bytes': 32, 'ownership': 'held_pipe_or_stdio_route'},
                   'independent_pipe_transfer': {'version': 1, 'syscall': 34, 'mode': '0x8000000000000000',
                       'request_bytes': 144, 'batch_max': 16, **resource_policy['pipes'],
                       'sdk_option_default': False, 'guest_qualification': 'not_run'},
                   'stream_lease': {'syscall': 80, 'status': 'claim_unsupported'},
                   'channel': {'syscall': 81, 'status': 'implemented_unqualified',
                               'create_action': 0, 'create_owner_limit': 4,
                               'extended_create_action': 7, 'extended_create_owner_limit': 6,
                               'create_request_bytes': 32, 'fork_pair_owner_limit': 8},
                   'ipc_wait': {'syscall': 85, 'receive_until_mode': 5, 'send_until_mode': 6,
                                'deadline': 'absolute_monotonic_ns', 'readiness_before_deadline': True,
                                'guest_qualification': 'not_run'},
                   'pio_grant': {'syscall': 82, 'status': 'implemented_unqualified'},
                   'irq_event': {'syscall': 83, 'status': 'implemented_unqualified'},
                   'pipe_atomic_flag': '0x8000000000000000'},
               'qualification': 'not_run', 'commands': commands,
               'inputs': initial_inputs,
               'newlib_build_receipt_sha256': sha(prefix.parent / 'receipt.json'),
               'gcc_source_archive_sha256': (json.loads((ROOT / 'src/ports/gcc/source_lock.json').read_text())['sha256']
                                             if args.cpp else None),
               'gcc_chrono_source_sha256': sha(chrono_source) if args.cpp else None,
               'gcc_source_tree': gcc_tree_before,
               'compiler': {'path': cross, 'sha256': sha(cross), 'version': '16.2.0'},
               'base_libgcc_sha256': sha(original) if args.cpp else None,
               'newlib_input': {name: sha(newlib / 'lib' / name) for name in ['libc.a', 'libm.a']},
               'artifacts': {str(p.relative_to(output)): sha(p) for p in output.rglob('*') if p.is_file() and p.name != 'manifest.json'}}
    verify_bundle(output, receipt['archive_provenance'])
    (output / 'manifest.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print('Built experimental threading SDK:', output)

if __name__ == '__main__':
    main()
