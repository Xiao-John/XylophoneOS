#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Admit exact newlib source bytes from the reviewed repository lock."""
import hashlib
from pathlib import Path
import re
import tempfile
import urllib.parse
import urllib.request

from host_archive import (chunk_bytes, digest_value, extraction_limits,
                          extract_verified_tar, read_json, verified_snapshot)

root = Path(__file__).resolve().parents[1]
lock_path = root / 'src/ports/newlib/source_lock.json'


def load_lock():
    lock = read_json(lock_path)
    version = lock['version']
    if (lock['schema'] != 1 or lock['component'] != 'newlib' or
            re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+\.[0-9]{8}', version) is None or
            lock['source_directory'] != 'newlib-' + version or
            lock['archive'] != 'newlib-' + version + '.tar.gz' or
            lock['upstream_url'] != 'https://sourceware.org/pub/newlib/' + lock['archive'] or
            type(lock['archive_bytes']) is not int or not 0 < lock['archive_bytes'] <= 64 * 1024**2):
        raise ValueError('invalid repository newlib source lock')
    digest_value(lock['archive_sha256'])
    return lock


class sourceware_redirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, request, response, code, message, headers, newurl):
        target = urllib.parse.urlsplit(newurl)
        if target.scheme != 'https' or target.netloc != 'sourceware.org':
            raise ValueError('newlib download may only redirect within the official HTTPS source')
        return super().redirect_request(request, response, code, message, headers, newurl)


def download_verified(destination, lock):
    """Never resume or publish partial/unverified bytes as a usable archive."""
    destination = Path(destination)
    with tempfile.TemporaryDirectory(prefix='.newlib-download-', dir=destination.parent) as temporary:
        pending = Path(temporary) / 'unverified'
        opener = urllib.request.build_opener(sourceware_redirect())
        with opener.open(lock['upstream_url'], timeout=120) as response, pending.open('xb') as output:
            digest, count = hashlib.sha256(), 0
            while block := response.read(min(chunk_bytes, lock['archive_bytes'] + 1 - count)):
                count += len(block)
                if count > lock['archive_bytes']:
                    raise ValueError('newlib download exceeds the source lock size')
                output.write(block)
                digest.update(block)
            if count != lock['archive_bytes'] or digest.hexdigest() != lock['archive_sha256']:
                raise ValueError('newlib download differs from the source lock')
        # Exclusive publication also prevents clobbering a caller's existing
        # archive. The verified descriptor-copy primitive closes path races.
        return verified_snapshot(pending, destination, lock['archive_sha256'], size=lock['archive_bytes'])


def snapshot(archive, directory):
    """directory is private and new; a cached extracted tree is never an input."""
    lock = load_lock()
    destination = Path(directory) / lock['archive']
    if archive is None:
        return download_verified(destination, lock)
    return verified_snapshot(archive, destination, lock['archive_sha256'], size=lock['archive_bytes'])


def extract(snapshot_path, directory):
    lock = load_lock()
    return extract_verified_tar(snapshot_path, directory, lock['source_directory'], compression='gz',
                                limits=extraction_limits(members=20000, file_bytes=32 * 1024**2,
                                                         total_bytes=256 * 1024**2))
