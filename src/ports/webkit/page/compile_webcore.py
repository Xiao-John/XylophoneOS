# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile out-of-tree WebCore units with the verified CMake target flags."""

from hashlib import sha256
import json
import os
from pathlib import Path
import re


def compile_units(build, sdk, binding, tools, sources, temporary, output, inputs, receipt, env, extra_flags=(),
                  required_headers=None):
    from link_local_page import compile_flags, run_logged, target_object, webkit

    receipt['compiler_recipe_sha256'] = inputs.bind(Path(__file__))
    flags = compile_flags(json.loads((build / 'compile_commands.json').read_bytes()), build)
    driver = webkit / 'icu/xos-compiler'
    receipt['compiler_wrapper_sha256'] = inputs.bind(driver)
    includes = temporary / 'includes.txt'
    includes.write_text('\n'.join(binding['cxx_runtime']['include_directories']) + '\n')
    (temporary / 'as').symlink_to(tools['as'])
    cxx = temporary / 'cxx'
    cxx.symlink_to(driver)
    env.update(COMPILER_PATH=str(temporary), XOS_ICU_CXX=str(tools['g++']),
               XOS_ICU_CXX_INCLUDES=str(includes), XOS_ICU_SDK=str(sdk),
               PATH=str(temporary) + os.pathsep + env['PATH'])
    if not sources or len({source.name for source in sources}) != len(sources):
        raise ValueError('Expected distinct WebCore compilation units')
    objects = []
    receipt['objects'] = {}
    for source in sources:
        inputs.bind(source)
        obj = temporary / (source.name + '.o')
        depfile = obj.with_suffix('.d')
        command = [cxx, *flags, *extra_flags, '-MD', '-MF', depfile, '-MT', 'page_object', '-c', source, '-o', obj]
        log = output / (source.name + '.log')
        info = run_logged(command, env, log, cwd=build)
        receipt['objects'][obj.name] = info
        if info['exit']:
            raise RuntimeError(f'Compiling {source.name} failed, see {log}')
        with obj.open('rb') as stream:
            target_object(stream.read(64), obj.name)
        target, _, rules = depfile.read_text().replace('\\\n', '').partition(':')
        if target != 'page_object':
            raise ValueError('Invalid page compilation dependency record')
        dependencies = [build / re.sub(r'\\(.)', r'\1', name).replace('$$', '$')
                        for name in re.findall(r'(?:\\.|[^\s\\])+', rules)]
        if required_headers and not set(required_headers.get(source.name, ())) <= set(dependencies):
            raise ValueError(f'Missing expected target header for {source.name}')
        if source not in dependencies:
            raise ValueError('Missing source in compiler dependencies')
        info['dependency_count'] = len(dependencies)
        info['dependency_sha256'] = sha256(b''.join(bytes.fromhex(inputs.bind(path))
                                                   for path in dependencies)).hexdigest()
        info['sha256'] = inputs.bind(obj)
        objects.append(obj)
    return objects
