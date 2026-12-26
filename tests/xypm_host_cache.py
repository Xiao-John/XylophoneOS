# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host-tool cache trusts only a private, owner-controlled directory."""
import os
import stat
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import xypm_image as xi  # noqa: E402


def main():
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        xi.tempfile.gettempdir = lambda: str(root)
        planted = root / ('xos_xypm_host_%d' % xi._uid())
        planted.mkdir()
        planted.chmod(0o777)
        used = xi._private_cache_root()
        assert used == planted, 'owned cache root was not tightened'
        mode = stat.S_IMODE(used.stat().st_mode)
        assert used.stat().st_uid == xi._uid() and (mode & 0o077) == 0, oct(mode)
        # A directory owned by somebody else must not be trusted.
        real_uid = xi._uid
        xi._uid = lambda: real_uid() + 1
        fallback = xi._private_cache_root()
        assert fallback != planted, 'accepted a foreign-owned cache root'
        assert (stat.S_IMODE(fallback.stat().st_mode) & 0o077) == 0
        xi._uid = real_uid
        target = root / 'target'
        target.write_bytes(b'keep')
        link = root / 'link'
        link.symlink_to(target)
        xi._write_private(link, b'bad')
        assert target.read_bytes() == b'keep', 'followed a symlink when writing cache'
        assert not link.is_symlink() and link.read_bytes() == b'bad'
        xi._write_private(root / 'plain', b'ok')
        assert (root / 'plain').read_bytes() == b'ok'
        tool = xi.host_tool()
        capacity = ROOT / 'src/shared/include/xos/resource_capacity.h'
        assert (tool.parent / 'xos/resource_capacity.h').read_bytes() == capacity.read_bytes()
        profile = ROOT / 'src/shared/include/xos/resource_profile.h'
        assert (tool.parent / 'xos/resource_profile.h').read_bytes() == profile.read_bytes()
        stamp = tool.with_suffix('.sha256')
        stamp.write_bytes(b'\xff\xfe')
        assert xi.host_tool() == tool
        assert stamp.read_text().strip() == xi.sha_file(tool), 'corrupt stamp was not rebuilt'
        # The nested include directory cannot redirect snapshot writes outside
        # the owned cache. Rebuild in a new private directory if it was replaced.
        (tool.parent / 'xos/resource_capacity.h').unlink()
        (tool.parent / 'xos/resource_profile.h').unlink()
        (tool.parent / 'xos').rmdir()
        outside = root / 'outside'
        outside.mkdir()
        (outside / 'resource_capacity.h').write_bytes(b'keep')
        (tool.parent / 'xos').symlink_to(outside, target_is_directory=True)
        rebuilt = xi.host_tool()
        assert rebuilt.parent != tool.parent and not (rebuilt.parent / 'xos').is_symlink()
        assert (outside / 'resource_capacity.h').read_bytes() == b'keep'
        assert (rebuilt.parent / 'xos/resource_capacity.h').read_bytes() == capacity.read_bytes()

        tree = root / 'snapshot_source'
        for name in ('scripts/xypm_disk_host.cpp', 'src/third_party/fatfs/ff.c',
                     'src/third_party/fatfs/ffconf.h', 'src/user/services/fatfs_unicode.cpp',
                     'src/shared/include/xos/resource_capacity.h', 'src/shared/include/xos/resource_profile.h'):
            path = tree / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'original\n')
        header = tree / 'src/shared/include/xos/resource_capacity.h'
        profile = tree / 'src/shared/include/xos/resource_profile.h'
        compiled = []
        profiles = []

        def compile_snapshot(command, check):
            include = Path(command[command.index('-I') + 1])
            source_paths = [Path(part) for part in command if part.endswith(('.c', '.cpp'))]
            assert source_paths and all(path.parent == include for path in source_paths)
            assert include != tree / 'src/shared/include'
            captured = (include / 'xos/resource_capacity.h').read_bytes()
            compiled.append(captured)
            profiles.append((include / 'xos/resource_profile.h').read_bytes())
            if len(compiled) == 1:
                # The current compile still uses the bytes whose digest chose
                # its cache directory, even if the checkout changes meanwhile.
                header.write_bytes(b'changed\n')
                assert captured == b'original\n'
            Path(command[command.index('-o') + 1]).write_bytes(b'helper:' + captured)

        with patch.object(xi, 'ROOT', tree), patch.object(xi.subprocess, 'run', compile_snapshot):
            original = xi.host_tool()
            changed = xi.host_tool()
            assert changed != original, 'capacity header did not invalidate the cache key'
            assert xi.host_tool() == changed and compiled == [b'original\n', b'changed\n']
            assert original.read_bytes() == b'helper:original\n'
            assert changed.read_bytes() == b'helper:changed\n'
            profile.write_bytes(b'new profile\n')
            changed_profile = xi.host_tool()
            assert changed_profile != changed, 'resource profile did not invalidate cache key'
            assert xi.host_tool() == changed_profile
            assert profiles == [b'original\n', b'original\n', b'new profile\n']
    print('XYPm_HOST_CACHE_OK')


if __name__ == '__main__':
    main()
