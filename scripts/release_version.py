# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Validate the repository release identifier before using it in paths or names."""

from pathlib import Path
import re


_VERSION_PATTERN = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]{0,63}')
_VERSION_ERROR = ('invalid VERSION: expected 1-64 ASCII letters, digits, dots, underscores, '
                  'or hyphens, starting with a letter or digit')


def validate_release_version(version):
    if not isinstance(version, str) or _VERSION_PATTERN.fullmatch(version) is None:
        raise ValueError(_VERSION_ERROR)
    return version


def read_release_version(path):
    """Read VERSION exactly, permitting only its conventional single trailing newline."""
    data = Path(path).read_bytes()
    if data.endswith(b'\n'):
        data = data[:-1]
    try:
        version = data.decode('ascii')
    except UnicodeDecodeError as error:
        raise ValueError(_VERSION_ERROR) from error
    return validate_release_version(version)


def release_directory(root, version):
    """Return a resolved, single-version directory confined beneath build/releases."""
    releases = (Path(root) / 'build/releases').resolve()
    candidate = (releases / validate_release_version(version)).resolve()
    if releases not in candidate.parents:
        raise ValueError('release directory escapes build/releases')
    return candidate


def main():
    root = Path(__file__).resolve().parents[1]
    try:
        version = read_release_version(root / 'VERSION')
    except ValueError as error:
        raise SystemExit(str(error)) from error
    print(version)


if __name__ == '__main__':
    main()
