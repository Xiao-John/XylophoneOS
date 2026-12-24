# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build and statically check the manual Vim candidate within the shared xypm envelope."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

from build_glibc_host_sdk import load
from glibc_g1_probe import clean_build_environment
from xypm_format import load_json, require, sha_file

ROOT = Path(__file__).resolve().parents[1]
VIM_SOURCE_DATE_EPOCH = '1704210671'
MEMBERS = {'vim.xpk', 'vim-receipt.json', 'vim-gcc-source-verification.json',
           'vim-build-environment.json', 'vim-runtime-source-check.json', 'ncurses-receipt.json',
           'terminfo-receipt.json'}


def vim_build_environment(inherited):
    env, _ = clean_build_environment(inherited)
    selectors = {'LIBS', 'PKG_CONFIG', 'PYTHONPATH', 'PYTHONHOME', 'ENV', 'BASH_ENV',
                 'TERMINFO', 'TERMINFO_DIRS', 'NCURSES_ROOT'}
    for name in list(env):
        if (name in selectors or name.startswith(('ac_cv_', 'vim_cv_'))
                or name.endswith(('_CFLAGS', '_CPPFLAGS', '_LDFLAGS', '_LIBS'))):
            del env[name]
    env.update(LC_ALL='C', CONFIG_SITE=os.devnull, PKG_CONFIG_PATH='', PKG_CONFIG_LIBDIR=os.devnull,
               SOURCE_DATE_EPOCH=VIM_SOURCE_DATE_EPOCH)
    return env


def upstream_locks():
    upstream = [load(ROOT / 'src/ports/ncurses/source_lock.json')]
    vim_lock = load(ROOT / 'src/ports/vim/source_lock.json')
    upstream.append({'url': vim_lock['codeload_url'], 'archive': 'vim-source.tar.gz',
                     'sha256': vim_lock['codeload_sha256']})
    gcc = load(ROOT / 'src/ports/gcc/source_lock.json')
    gcc_auth = load(ROOT / 'src/ports/gcc/shared_source_auth.json')
    upstream.extend(({'url': gcc['source_url'], 'archive': gcc['source_archive'], 'sha256': gcc['sha256']},
                     {'url': gcc_auth['signature_url'], 'archive': gcc['source_archive'] + '.sig',
                      'sha256': gcc_auth['signature_sha256']},
                     {'url': gcc_auth['keyring_url'], 'archive': 'gnu-keyring.gpg',
                      'sha256': gcc_auth['keyring_sha256']}))

    return upstream


def build_vim(directory, sdk, profile, sources, bundle, run):
    vim_env = vim_build_environment(os.environ)
    gcc_lock = load(Path('src/ports/gcc/source_lock.json'))
    compiler_version = subprocess.check_output(['x86_64-elf-gcc', '-dumpfullversion', '-dumpversion'],
                                               env=vim_env, text=True).strip()
    if compiler_version != gcc_lock['version']:
        raise ValueError('Vim compiler version differs from locked GCC source version')
    gcc_archive = sources / gcc_lock['source_archive']
    gcc_verification = directory / 'gcc-source-verification'
    run('python3', 'scripts/verify_gcc_shared_source.py', '--archive', gcc_archive,
        '--signature', sources / (gcc_lock['source_archive'] + '.sig'),
        '--keyring', sources / 'gnu-keyring.gpg', '--output', gcc_verification, env=vim_env)
    shutil.copyfile(gcc_verification / 'report.json', bundle / 'vim-gcc-source-verification.json')
    vim_source = sources / 'vim-source.tar.gz'
    vim_lock = load(Path('src/ports/vim/source_lock.json'))
    if sha_file(vim_source) != vim_lock['codeload_sha256']:
        raise ValueError('Vim source archive differs from lock')
    with tarfile.open(vim_source) as archive:
        root = archive.getmember('vim-' + vim_lock['commit'])
        if not root.isdir() or root.mtime != int(VIM_SOURCE_DATE_EPOCH):
            raise ValueError('Vim source date epoch differs from locked archive')
    ncurses = directory / 'ncurses'
    run('python3', 'scripts/probe_ncursesw.py', '--archive', sources / 'ncurses-6.5.tar.gz',
        '--sdk', sdk / 'sysroot', '--glibc-profile', profile, '--output', ncurses,
        '--build', '--xopen-source', '700', '--no-sigwinch', env=vim_env)
    terminfo = directory / 'terminfo'
    run('python3', 'scripts/build_ncursesw_terminfo.py', '--archive', sources / 'ncurses-6.5.tar.gz',
        '--target-probe', ncurses, '--output', terminfo, env=vim_env)
    vim = directory / 'vim'
    run('python3', 'src/ports/vim/build_probe.py', '--archive', sources / 'vim-source.tar.gz',
        '--sdk', sdk, '--profile', profile, '--ncurses', ncurses, '--output', vim, env=vim_env)
    (bundle / 'vim-build-environment.json').write_text(json.dumps({
        'source_date_epoch': int(VIM_SOURCE_DATE_EPOCH), 'locale': vim_env['LC_ALL'],
        'configure_site': 'disabled', 'inherited_build_selectors': 'removed',
        'scope': 'vim, ncurses, and terminfo build subprocesses',
    }, sort_keys=True) + '\n')
    run('python3', 'src/ports/vim/package.py', '--build', vim, '--ncurses', ncurses,
        '--terminfo', terminfo, '--sdk', sdk, '--profile', profile, '--output', bundle / 'vim.xpk',
        '--revision', os.environ['XOS_RELEASE_REVISION'])
    check = subprocess.run(['python3', 'src/ports/vim/verify_runtime_source.py', '--archive',
                            str(sources / 'vim-source.tar.gz'), '--package', str(bundle / 'vim.xpk')],
                           check=True, stdout=subprocess.PIPE)
    (bundle / 'vim-runtime-source-check.json').write_bytes(check.stdout)

    for source, name in ((vim / 'receipt.json', 'vim-receipt.json'),
                         (ncurses / 'report.json', 'ncurses-receipt.json'),
                         (terminfo / 'receipt.json', 'terminfo-receipt.json')):
        shutil.copyfile(source, bundle / name)


def verify_vim(bundle, source, files, sdk, package, receipt, embedded, sdk_manifest_sha256):
    """Compare the verified XPK payload and its embedded records with the candidate inputs."""
    lock = load_json(ROOT / 'src/ports/vim/source_lock.json')
    auth = load_json(ROOT / 'src/ports/gcc/shared_source_auth.json')
    ncurses = load_json(bundle / 'ncurses-receipt.json')
    terminfo = load_json(bundle / 'terminfo-receipt.json')
    gcc = load_json(bundle / 'vim-gcc-source-verification.json')
    runtime = load_json(bundle / 'vim-runtime-source-check.json')
    environment = load_json(bundle / 'vim-build-environment.json')
    inputs = source['inputs']
    upstream = source['upstream_inputs']
    require(source.get('vim_only') is True and all(upstream.get(item['archive']) == item['sha256']
            for item in upstream_locks()), 'Vim upstream input differs from lock')
    require(gcc.get('status') == 'upstream_signature_verified' and gcc.get('gpgv_exit') == 0
            and gcc.get('component') == 'gcc'
            and gcc.get('source_lock_sha256') == inputs['src/ports/gcc/source_lock.json']
            and gcc.get('authentication_lock_sha256') == inputs['src/ports/gcc/shared_source_auth.json']
            and all(gcc.get(key) == auth[key] for key in ('archive_sha256', 'signature_sha256',
                    'keyring_sha256', 'primary_fingerprint', 'signing_fingerprint')),
            'Vim GCC source verification differs from authentication lock')
    require(environment.get('source_date_epoch') == int(VIM_SOURCE_DATE_EPOCH)
            and environment.get('locale') == 'C' and environment.get('configure_site') == 'disabled'
            and environment.get('inherited_build_selectors') == 'removed', 'Vim build environment differs')
    entries = {item['path']: item for item in package['files']}
    require(package['id'] == embedded.get('package') == 'thirdparty.vim'
            and package['revision'] == embedded.get('revision') == source['release_revision']
            and package['upstream_version'] == lock['version'] and not package['runtime_dependencies']
            and package['build_receipt']['path'] == 'usr/share/vim/build_receipt.json'
            and embedded.get('vim_build') == receipt and embedded.get('vim_build_receipt_sha256') == files['vim-receipt.json']
            and embedded.get('profile_sha256') == receipt.get('profile_sha256') == files['profile.json']
            and receipt.get('status') == 'cross_linked_guest_not_run' and receipt.get('modified_by') == 'XylophoneOS'
            and receipt.get('sdk_manifest_sha256') == sdk_manifest_sha256
            and receipt.get('build_recipe_sha256') == inputs['src/ports/vim/build_probe.py']
            and receipt.get('source_lock_sha256') == inputs['src/ports/vim/source_lock.json']
            and receipt.get('source_commit') == lock['commit'] and receipt.get('source_sha256') == lock['codeload_sha256']
            and entries['usr/bin/vim']['role'] == 'executable'
            and entries['usr/bin/vim']['sha256'] == embedded.get('public_elf_sha256')
            and embedded.get('objcopy_sha256') == sdk['tools']['x86_64-elf-objcopy']['sha256'],
            'Vim package differs from source, profile or SDK')
    require(ncurses.get('runtime_family') == 'glibc' and ncurses.get('archive_valid') is True
            and ncurses.get('inputs_unchanged') is True and ncurses.get('sdk_profile_sha256') == files['profile.json']
            and embedded.get('ncurses_report_sha256') == files['ncurses-receipt.json']
            and embedded.get('terminfo_receipt_sha256') == files['terminfo-receipt.json']
            and terminfo.get('status') == 'built_guest_not_run' and terminfo.get('entry') == 'x/xterm'
            and terminfo.get('target_report_sha256') == files['ncurses-receipt.json']
            and terminfo.get('source_sha256') == embedded.get('ncurses_source_sha256') ==
                ncurses.get('source_sha256') == upstream['ncurses-6.5.tar.gz']
            and terminfo.get('target_library_sha256') == embedded.get('ncurses_archive_sha256') ==
                receipt.get('ncurses_sha256') == ncurses['archive_sha256']
            and terminfo.get('entry_sha256') == embedded.get('terminfo_sha256') ==
                entries['usr/share/terminfo/x/xterm']['sha256'], 'Vim terminal inputs differ')
    prefix = 'usr/share/vim/vim91/'
    tree = hashlib.sha256()
    # The producer sorts Path objects component by component (including directories).
    names = sorted((name for name in entries if name.startswith(prefix)), key=Path)
    for name in names:
        tree.update(name[len(prefix):].encode() + b'\0' + bytes.fromhex(entries[name]['sha256']))
    require(names and receipt.get('runtime_guest_path') == '/' + prefix.rstrip('/')
            and receipt.get('runtime_tree_sha256') == tree.hexdigest()
            and runtime == {'status': 'passed', 'source_sha256': lock['codeload_sha256'],
                            'xpk_sha256': files['vim.xpk'], 'runtime_files': len(names)}
            and receipt.get('runtime_files') == len(names), 'Vim runtime differs from reviewed package inputs')
