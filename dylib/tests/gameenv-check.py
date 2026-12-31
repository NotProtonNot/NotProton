#!/usr/bin/env python3
"""Exercise the actual launcher's prefix-file reader and environment forwarding."""
from pathlib import Path
import os
import subprocess
import tempfile

source = Path('dylib/feats/compat_run.sh').read_text()
reader = source[source.index('np_game_env_text=""'):source.index('np_feat_first() {')]
lookup = source[source.index('np_feat_env_value() {'):source.index('np_feat_shared_on() {')]
collect = source[source.index('# Forward custom names'):source.index('# Anything this script does not know by name')]
start = source.index('  while IFS= read -r np_game_env_line; do', source.index('game_cwd=\"$(pwd)\"'))
# First loop is the copied-runner path; the second emits open --env arguments.
start = source.index('  while IFS= read -r np_game_env_line; do', start + 1)
forward = source[start:source.index('  # Prepended first', start)]
with tempfile.TemporaryDirectory(prefix='notproton-env-') as root:
    path = Path(root)
    marker = path / 'must-not-exist'
    text = (f'# comment\r\n\r\n FOO =old\r\nFOO=two words=ok\nEMPTY=\n'
            f'LITERAL=$(touch {marker}); `touch {marker}` $HOME "quoted"\n'
            'UNICODE=Français 日本語\nname=game-name\nlog=game-log\n'
            'WINEMSYNC=1\nWINEDEBUG=-all\nDXMT_CONFIG=a=b\nNOTPROTON_TRUEHDR=1\n'
            'UID=0\nDYLD_INSERT_LIBRARIES=/bad\nPATH=/bad\nWINEPREFIX=/bad\nNOTPROTON_GAME_CWD=/bad\nBAD-NAME=no\n'
            'LAST=no-newline')
    (path / 'notproton.env').write_text(text)
    script = reader + '\nnp_game_env_pairs=""\n' + collect + '\nset -- game.exe "argument with spaces"\n' + forward + '''
    printf '%s\\0' "$WINEMSYNC" "$WINEDEBUG" "$DXMT_CONFIG" "$NOTPROTON_TRUEHDR" "${NOTPROTON_GAME_CWD-}" "$log" "$@"
    '''
    env = dict(os.environ, STEAM_COMPAT_DATA_PATH=root, verb='waitforexitandrun', log='launcher-log')
    probe = reader + lookup + 'np_feat_env_value FOO; printf %s "$np_feat_value"'
    assert subprocess.check_output(['sh', '-ec', probe], env=env) == b'two words=ok'
    result = subprocess.check_output(['sh', '-ec', script], env=env).decode().split('\0')[:-1]
    assert result[:6] == ['1', '-all', 'a=b', '1', '', 'launcher-log'], result
    args = result[6:]
    assert args[-2:] == ['game.exe', 'argument with spaces'], args
    pairs = args[:-2]
    assert pairs[::2] == ['--env'] * (len(pairs) // 2)
    forwarded = dict(item.split('=', 1) for item in pairs[1::2])
    assert forwarded == dict(FOO='two words=ok', EMPTY='',
        LITERAL=f'$(touch {marker}); `touch {marker}` $HOME "quoted"',
        UNICODE='Français 日本語', name='game-name', log='game-log', LAST='no-newline'), forwarded
    # Exercise the copied-runner branch without invoking the game.
    direct_start = source.index('   while IFS= read -r np_game_env_line; do', source.index('game_cwd="$(pwd)"'))
    direct_end = source.index('   while IFS= read -r np_feat_pair; do', direct_start)
    direct = source[direct_start:direct_end]
    direct_script = reader + '\nnp_game_env_pairs=""\n' + collect + '\nset -- /wine game.exe "argument with spaces"\n' + direct + "\nprintf '%s\\0' \"$@\"\n"
    values = subprocess.check_output(['sh', '-ec', direct_script], env=env).decode().split('\0')[:-1]
    assert values[-3:] == ['/wine', 'game.exe', 'argument with spaces'], values
    assert dict(item.split('=',1) for item in values[:-3]) == forwarded, values
    assert not marker.exists(), 'Values must never run as shell commands'
    env['verb'] = 'runinprefix'
    out = subprocess.check_output(['sh', '-ec', reader + 'printf %s "$np_game_env_text"'], env=env)
    assert out == b'', 'Helper launches do not import per-game settings'
    (path / 'notproton.env').write_text('# notproton-disabled\n# FOO=disabled\n# WINEMSYNC=1\n')
    env['verb'] = 'waitforexitandrun'
    out = subprocess.check_output(['sh', '-ec', reader + 'printf %s "$np_game_env_text"'], env=env)
    assert out == b'', 'Disabled environment file produces no variables'
    (path / 'notproton.env').unlink()
    out = subprocess.check_output(['sh', '-ec', reader + 'printf %s "$np_game_env_text"'], env=env)
    assert out == b'', 'No file means no custom environment'
print('==> gameenv: literal values, duplicates, Unicode, empty values, argv and helper isolation pass')
