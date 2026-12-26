# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Validate the imported Skia encoder selection for XOS consumers."""

from pathlib import Path

from raster.build_target import digest, encoding_formats, verify_encoder_archive
from webp.mux_target import load_mux_target


def with_encoders(raster):
    fields = ('encoding_formats', 'webp_target_manifest_sha256', 'webp_verifier_sha256')
    if not any(name in raster for name in fields):
        return False
    if not all(name in raster for name in fields) or raster['encoding_formats'] != encoding_formats:
        raise ValueError('Incomplete Skia encoder configuration')
    return True


def encoder_inputs(raster_target, raster, webp_target, sdk_build, sdk_profile):
    enabled = with_encoders(raster)
    library = raster_target / 'cmake/libskia_raster.a'
    if digest(library) != raster['artifacts']['cmake/libskia_raster.a']:
        raise ValueError('Skia archive differs from raster manifest')
    if verify_encoder_archive(library, enabled) != raster['skia_source_count']:
        raise ValueError('Skia member count differs from source selection')
    if not enabled:
        if webp_target is not None or sdk_profile is not None:
            raise ValueError('Unexpected WebPMux inputs for a raster without encoders')
        return None
    if webp_target is None or sdk_profile is None:
        raise ValueError('Skia encoders require a WebPMux build and an SDK profile')
    mux = load_mux_target(webp_target, sdk_build, sdk_profile)
    verifier = Path(__file__).resolve().parents[1] / 'webp/mux_target.py'
    if (mux['manifest_sha256'] != raster['webp_target_manifest_sha256']
            or digest(verifier) != raster['webp_verifier_sha256']
            or mux['sdk_manifest_sha256'] != raster['sdk_manifest_sha256']
            or mux['profile_binding'] != raster['profile_binding']):
        raise ValueError('WebPMux installation differs from Skia encoder inputs')
    return mux
