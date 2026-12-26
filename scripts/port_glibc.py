# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Static glibc flags for ports whose upstream builds require object-level control."""
import shutil

from xypm_format import load_json, require, sha_file
from xypm_sdk_profile import verify_profile


class GlibcPort:
    def __init__(self, sdk, profile_path, work, compiler):
        self.sdk = sdk
        self.profile_path = profile_path
        self.profile = load_json(profile_path)
        self.binding = verify_profile(self.profile, 'glibc', sdk)
        sysroot = sdk / 'sysroot'
        lib = sysroot / 'usr/lib'
        tools = work / 'glibc-tools'
        tools.mkdir()
        metadata = load_json(sdk / 'manifest.json')
        require(sha_file(compiler) == metadata['tools']['x86_64-elf-gcc']['sha256'],
                'compiler differs from glibc SDK')
        for name in ('as', 'ld'):
            tool = shutil.which('x86_64-elf-' + name)
            require(tool and sha_file(tool) == metadata['tools']['x86_64-elf-' + name]['sha256'],
                    'binutils differs from glibc SDK: ' + name)
            (tools / name).symlink_to(tool)
        self.flags = [f'--sysroot={sysroot}', f'-B{tools}/', '-nostdinc',
                      '-isystem', str(sysroot / 'usr/include'),
                      '-isystem', str(lib / 'compiler-include'), '-D_GNU_SOURCE',
                      '-ftls-model=local-exec', '-ffunction-sections', '-fdata-sections']
        self.start = [*self.flags, '-nostdlib', '-static', '-no-pie', '-Wl,--build-id=none',
                      '-Wl,--gc-sections,-z,noexecstack,-z,max-page-size=4096',
                      '-T', str(sysroot / 'user.ld'),
                      *(str(lib / name) for name in ('xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o'))]
        self.end = ['-Wl,--start-group',
                    *(str(lib / name) for name in ('libc.a', 'libm.a', 'libxos_terminal.a', 'libgcc.a')),
                    '-Wl,--end-group', str(lib / 'crtend.o'), str(lib / 'crtn.o')]

    def check(self):
        require(load_json(self.profile_path) == self.profile and
                verify_profile(self.profile, 'glibc', self.sdk) == self.binding,
                'glibc SDK or profile changed during port build')
