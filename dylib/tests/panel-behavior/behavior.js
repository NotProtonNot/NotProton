// What the panel renders, checked against both forms of the one payload.
'use strict';
const { panel, walk, details, runner, liveList, FORMS } = require('./harness');

const emit = process.argv[2];
if (!emit) { console.error('usage: behavior.js <emit>'); process.exit(2); }

let failed = 0;
for (const form of Object.keys(FORMS)) {
  const { render: P, written } = panel(emit, form);
  const t = runner(form);
  const nodes = opts => walk(P({ details: details(opts + ' %command%') }));
  const toggles = ns => ns.filter(x => x.type === 'Toggle').map(x => x.props.label);
  const sections = ns => ns.filter(x => x.type === 'Section').map(x => x.props.label.split(' ')[0]);
  const last = () => (written.length ? written[written.length - 1].opts : '');

  t.ok(P({ details: details('', { vecPlatforms: ['osx'], strCompatToolName: '' }) }) === null,
       'a mac build with nothing pinned renders no panel');
  const shortcut = (exe, tool = '') => P({ details: details('', { unAppID: 3420702832,
    vecPlatforms: ['windows', 'osx', 'linux'], strCompatToolName: tool, strShortcutExe: exe }) });
  for (const exe of ['"/Games/a.exe"', '/Games/A.EXE'])
    t.ok(shortcut(exe) !== null, `a shortcut to ${exe} renders the panel before a tool name reaches the page`);
  for (const exe of ['"/System/Applications/Calculator.app"', '/usr/bin/true', undefined])
    t.ok(shortcut(exe) === null, `a shortcut to ${exe} with no tool renders no panel`);
  t.ok(shortcut('/Games/a.bat', 'notproton') !== null, 'a shortcut with a NotProton tool renders the panel');

  // Another tool can sit in the same folder -- FEXMac runs macOS on macOS -- and these
  // settings are CrossOver's, so it gets nothing from us rather than the wrong page.
  t.ok(P({ details: details('', { strCompatToolName: 'fexmac' }) }) === null,
       'a tool NotProton did not install renders no panel');
  t.ok(P({ details: details('', { vecPlatforms: ['osx'], strCompatToolName: 'fexmac' }) }) === null,
       'including on the mac builds that tool is for');
  t.ok(P({ details: details('', { strCompatToolName: 'notproton-26.3' }) }) !== null,
       'while one of ours still renders');
  t.ok(panel(emit, form, undefined, { tools: [] }).render({ details: details('', { strCompatToolName: '' }) }) !== null,
       'an unpinned game renders with no tool list');
  {
    const { render: PA } = panel(emit, form, undefined,
                                 { tools: ['notproton-26.3', 'arc-compat=26.3.0.39832'] });
    const shown = tool => {
      const n = PA({ details: details('', { strCompatToolName: tool }) });
      return n === null ? [] : sections(walk(n));
    };
    t.ok(shown('arc-compat').includes('Graphics') && shown('notproton-26.3').includes('Graphics'),
         'a tool that runs our run script on a CrossOver build gets the CrossOver sections');
    t.ok(!shown('fexmac').includes('Graphics'), 'while a tool that runs no CrossOver build does not');
  }
  {
    const HIDE = JSON.stringify([
      { k: 'NOTPROTON_FEXMAC', l: 'FEXMac', on: '1', off: '', dep: '', d: '', cw: ['fexmac*'], hc: 1 },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PH, written: hwritten } = panel(emit, form, undefined,
      { feats: HIDE, tools: ['notproton-26.3', 'fexmac-cx=26.3.0.39832'] });
    const under = tool => {
      const n = PH({ details: details('', { strCompatToolName: tool }) });
      return n === null ? [] : walk(n);
    };
    const cx = tool => sections(under(tool)).filter(l => l === 'Graphics' || l === 'Controllers');
    t.ok(cx('fexmac-cx').length === 0 && under('fexmac-cx').some(x => x.props && x.props.label === 'FEXMac'),
         'a plugin can hide the CrossOver sections from the tools it names, keeping its own rows');
    t.ok(cx('notproton-26.3').length === 2, 'and no other tool loses them');
    hwritten.length = 0;
    under('fexmac-cx').find(x => x.props && x.props.label === 'FEXMac').props.onChange(true);
    t.ok(hwritten.length === 1 && hwritten[0].opts === 'NOTPROTON_FEXMAC=1 %command%',
         'its rows still write the key our run script reads');
  }

  {
    const APPS = JSON.stringify([
      { k: 'NOTPROTON_FH', l: 'Forza only', on: '1', off: '', dep: '', d: '', ap: ['2483190'] },
      { k: 'NOTPROTON_ANY', l: 'Any game', on: '1', off: '', dep: '', d: '' },
    ]).replace(/"(\w+)":/g, '$1:');
    const labels = (render, app) => walk(render({ details: details('', { unAppID: app }) }))
      .filter(x => x.props && x.props.label).map(x => x.props.label);
    const { render: PA } = panel(emit, form, undefined, { feats: APPS });
    t.ok(labels(PA, 2483190).includes('Forza only'), 'apps: shown for its game');
    t.ok(!labels(PA, 287700).includes('Forza only') && labels(PA, 287700).includes('Any game'),
         'apps: hidden for any other game');
    const { render: PS } = panel(emit, form, undefined, { feats: APPS, showAll: 1 });
    t.ok(labels(PS, 287700).includes('Forza only'), 'apps: show all');
    const live = { document: { documentElement: { lang: 'en' } }, MSCXShowAllPlugins: true };
    const { render: PL } = panel(emit, form, live, { feats: APPS });
    t.ok(labels(PL, 287700).includes('Forza only'), 'apps: show all, switched on this session');
  }

  {
    const PRESENT = JSON.stringify([
      { k: 'NOTPROTON_HERE', l: 'Here only', on: '1', off: '', dep: '', d: '', pr: 1 },
      { k: 'NOTPROTON_ANY', l: 'Any game', on: '1', off: '', dep: '', d: '' },
    ]).replace(/"(\w+)":/g, '$1:');
    const labels = (render, app) => walk(render({ details: details('', { unAppID: app }) }))
      .filter(x => x.props && x.props.label).map(x => x.props.label);
    const asked = [];
    const g = { document: { documentElement: { lang: 'en' } }, dispatchEvent() {},
                MSCXRoute: (r, a) => { asked.push([r, a]); return new Promise(() => {}); },
                MSCXPresent: { 3000000001: { k: ['NOTPROTON_HERE'], t: Date.now() },
                               3000000002: { k: [], t: Date.now() } } };
    const { render: PR } = panel(emit, form, g, { feats: PRESENT });
    t.ok(labels(PR, 3000000001).includes('Here only'), 'present: shown where its file is');
    t.ok(!labels(PR, 3000000002).includes('Here only') && labels(PR, 3000000002).includes('Any game'),
         'present: hidden where it isn\'t');
    t.ok(!asked.length, 'present: a fresh answer isn\'t asked again');
    t.ok(!labels(PR, 3000000003).includes('Here only')
         && asked.some(([r, a]) => r === 'NotProton.PluginPresent#1' && a === 3000000003),
         'present: hidden until NotProton says, and asked for');
    const { render: PRS } = panel(emit, form, { ...g, MSCXShowAllPlugins: undefined }, { feats: PRESENT, showAll: 1 });
    t.ok(labels(PRS, 3000000002).includes('Here only'), 'present: show all');
  }

  // For a tool we did not install there is no run script of ours in the launch, so the
  // panel writes what that script would have exported: the dylib on the insert list and
  // the plugin's own env, in the form that carries a variable without our launch hook.
  const PORTABLE = JSON.stringify([
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', off: '', dep: '', d: '', cw: ['*'],
      rq: '/lib/libhud.dylib', ev: ['HUD=1'] },
    { k: 'NOTPROTON_WINEY', l: 'Winey', on: '1', off: '', dep: '', d: '', cw: ['*'],
      rq: '/lib/libwine.dylib', rn: 1 },
    { k: 'NOTPROTON_NOTHING', l: 'Nothing', on: '1', off: '', dep: '', d: '', cw: ['*'] },
    { k: 'NOTPROTON_NAMED', l: 'Named', on: '1', off: '', dep: '', d: '', cw: ['winwine'],
      ev: ['NAMED=1'] },
    { k: 'NOTPROTON_NAMED_SUB', l: 'Named sub', on: '1', off: '', dep: 'NOTPROTON_NAMED', d: '',
      ev: ['NAMED_SUB=1'] },
  ]).replace(/"(\w+)":/g, '$1:');
  {
    const { render: PO, written: owritten } = panel(emit, form, liveList(PORTABLE, ['fexmac']), { feats: PORTABLE });
    const row = (tool, opts) => walk(PO({ details: details(opts, { strCompatToolName: tool }) }))
      .find(x => x.props && x.props.label === 'Hud');
    const labels = tool => walk(PO({ details: details('', { strCompatToolName: tool }) }))
      .filter(x => x.props && x.props.label).map(x => x.props.label);

    t.ok(labels('fexmac').includes('Hud'), 'a plugin a launch option can carry is offered');
    t.ok(!labels('fexmac').includes('Winey'),
         'one wanting a staged DLL or an override is not, since only our runner does those');
    t.ok(!labels('fexmac').includes('Nothing'), 'and neither is one with nothing to deliver');
    t.ok(!labels('fexmac').includes('Graphics'), 'the CrossOver sections stay behind');

    t.ok(PO({ details: details('', { strCompatToolName: 'otherwine' }) }) === null,
         'an unsupported tool shows no plugins');
    t.ok(labels('winwine').filter(l => l !== 'Developer').join('|') === 'Named',
         'one that isn\'t macOS to macOS shows only the rows that name it');
    t.ok(walk(PO({ details: details('/usr/bin/env NAMED=1 %command%', { strCompatToolName: 'winwine' }) }))
           .some(x => x.props && x.props.label === 'Named sub'),
         'and their sub-options');
    t.ok(!labels('fexmac').includes('Named'), 'a row naming another tool stays off a macOS one');
    t.ok(panel(emit, form, undefined, { feats: PORTABLE })
           .render({ details: details('', { strCompatToolName: 'fexmac' }) }) === null,
         'no plugins show until the tool list loads');

    owritten.length = 0;
    row('fexmac', '').props.onChange(true);
    t.ok(owritten[0].opts ===
         '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%',
         'switching it on writes the dylib and the env through env, named in full');
    t.ok(!row('fexmac', '').props.checked, 'it reads as off before any of that is there');
    t.ok(row('fexmac', '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%').props.checked,
         'and as on once it is');
    t.ok(row('fexmac', 'env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%').props.checked,
         'including from a hand-typed bare env');
    owritten.length = 0;
    row('fexmac', '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib:/other.dylib HUD=1 %command%')
      .props.onChange(false);
    t.ok(owritten[0].opts === '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/other.dylib %command%',
         'switching it off takes its own entry out and leaves the rest');
    owritten.length = 0;
    row('fexmac', '/usr/bin/env DYLD_INSERT_LIBRARIES=/their.dylib %command%')
      .props.onChange(true);
    t.ok(owritten[0].opts ===
         '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 DYLD_INSERT_LIBRARIES=/their.dylib %command%',
         'a DYLD_INSERT_LIBRARIES typed by hand is left alone');
    t.ok(row('notproton-26.3', '').props.checked === false,
         'and under one of ours the row is the toggle it always was');
    owritten.length = 0;
    row('notproton-26.3', '').props.onChange(true);
    t.ok(owritten[0].opts === 'NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%',
         'under one of ours it writes the same form');
    t.ok(row('notproton-26.3', 'NOTPROTON_HUD=1 %command%').props.checked,
         'an old save of its switch still reads as on');
    owritten.length = 0;
    row('notproton-26.3', 'NOTPROTON_HUD=1 %command%').props.onChange(false);
    t.ok(owritten[0].opts === '', 'and switching it off clears the old switch');
    owritten.length = 0;
    row('notproton-26.3', 'NOTPROTON_HUD=1 %command%').props.onChange(true);
    t.ok(owritten[0].opts === 'NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%',
         'and switching it on replaces it with the shared form');
  }

  {
    const DFLT = JSON.stringify([
      { k: 'NOTPROTON_DW', l: 'Dw', on: '1', off: '', dep: '', d: '', rn: 1, pd: 1, de: 1 },
      { k: 'NOTPROTON_DP', l: 'Dp', on: '1', off: '', dep: '', d: '', cw: ['rosetta', 'fex', 'native', 'fexmac'],
        rq: '/lib/d.dylib', ar: 3, ev: ['D=1'], pd: 3, de: 3 },
      { k: 'NOTPROTON_DRES', l: 'Dres', on: '1', off: '', dep: '', d: '', cw: ['native'],
        rq: '/lib/d.dylib', ar: 3, ev: ['DYLD_FALLBACK_LIBRARY_PATH=/l'], pd: 2 },
      { k: 'NOTPROTON_DOFF', l: 'Doff', on: '1', off: 'no', dep: '', d: '', rn: 1, pd: 1, de: 1 },
      { k: 'NOTPROTON_DAPP', l: 'Dapp', on: '1', off: '', dep: '', d: '', rn: 1, ap: ['1'], pd: 1, de: 1 },
      { k: 'NOTPROTON_DSUB', l: 'Dsub', on: '1', off: '', dep: 'NOTPROTON_DW', d: '', rn: 1, pd: 1, de: 1 },
    ]).replace(/"(\w+)":/g, '$1:');
    const tools = ['notproton', 'notproton-26.3'];
    const g = liveList(DFLT, ['np-native', 'fexmac']);
    const { render: PD, written: dw } = panel(emit, form, g, { feats: DFLT, tools, showAll: true,
      flavors: ['notproton=rosetta', 'notproton-26.3=rosetta', 'np-native=native', 'fexmac=macos'] });
    const row = (l, opts, tool = 'notproton-26.3') =>
      walk(PD({ details: details(opts, { strCompatToolName: tool }) })).find(x => x.props && x.props.label === l);
    const wrote = f => { dw.length = 0; f(); return dw.length ? dw[0].opts : null; };

    t.ok(row('Dw', '').props.checked, 'a row on by default for Windows games reads as on with no launch option');
    t.ok(wrote(() => row('Dw', '').props.onChange(false)) === 'NOTPROTON_DW=0 %command%',
         'switching it off writes 0 for its key');
    t.ok(!row('Dw', 'NOTPROTON_DW=0 %command%').props.checked, 'which reads as off');
    t.ok(wrote(() => row('Dw', 'NOTPROTON_DW=0 %command%').props.onChange(true)) === '',
         'and switching it on again leaves no launch option');
    t.ok(wrote(() => row('Doff', '').props.onChange(false)) === 'NOTPROTON_DOFF=no %command%',
         'a row with an off value writes that instead');
    t.ok(!row('Dapp', '').props.checked, 'a row for other games is not on by default for this one');
    t.ok(row('Dsub', '').props.checked, 'a sub-option on by default is on while its parent is');
    t.ok(!row('Dsub', 'NOTPROTON_DW=0 %command%'), 'and goes with the parent when the game turns that off');
    t.ok(wrote(() => row('Dsub', '').props.onChange(false)) === 'NOTPROTON_DSUB=0 %command%',
         'it can be turned off on its own');
    t.ok(row('Dp', '').props.checked, 'a row the launch options can carry reads as on too');
    t.ok(wrote(() => row('Dp', '').props.onChange(false)) === 'NOTPROTON_DP=0 %command%',
         'and switching it off writes only the key');
    t.ok(wrote(() => row('Dp', 'NOTPROTON_DP=0 %command%').props.onChange(true)) === '',
         'switching it back on clears that');
    t.ok(row('Dp', '', 'np-native').props.checked, 'a game on Native (with plugins) follows the macOS bit');
    t.ok(wrote(() => row('Dp', '', 'np-native').props.onChange(false)) === '/usr/bin/env NOTPROTON_DP=0 %command%',
         'and is turned off the same way');
    t.ok(row('Dp', 'NOTPROTON_DP=1 %command%', 'np-native').props.checked,
         'as does one whose key holds its on value, which the native tool also runs with');
    t.ok(!row('Dres', '', 'np-native').props.checked,
         'a row the dylib doesn\'t mark for macOS games is not on by default there');
    t.ok(!row('Dp', '', 'fexmac').props.checked, 'a macOS tool of someone else\'s has no defaults');
    g.MSCXPluginDefaults = { NOTPROTON_DW: 0 };
    t.ok(!row('Dw', '').props.checked, 'a default Settings has just turned off is off');
    delete g.MSCXPluginDefaults;
  }

  {
    const ARCH = JSON.stringify([
      { k: 'NOTPROTON_ARM', l: 'Arm', on: '1', off: '', dep: '', d: '', cw: ['*'], rq: '/lib/arm.dylib', ar: 2 },
      { k: 'NOTPROTON_INTEL', l: 'Intel', on: '1', off: '', dep: '', d: '', cw: ['*'], rq: '/lib/x.dylib', ar: 1 },
      { k: 'NOTPROTON_TEXT', l: 'Text', on: '1', off: '', dep: '', d: '', cw: ['*'], rq: '/lib/t.dylib', ar: 0 },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PA } = panel(emit, form, liveList(ARCH, ['fexmac']), { feats: ARCH });
    const st = (tool, l) => {
      const r = walk(PA({ details: details('', { strCompatToolName: tool }) }))
        .find(x => x.props && typeof x.props.label === 'string' && x.props.label.startsWith(l));
      return r ? (r.props.disabled ? 'off' : 'on') : 'gone';
    };
    t.ok(st('notproton-26.3', 'Intel') === 'on' && st('notproton-26.3', 'Arm') === 'off',
         'under Rosetta only an x86_64 dylib can be switched on');
    t.ok(st('fexmac', 'Arm') === 'on' && st('fexmac', 'Intel') === 'on',
         'another tool takes either');
    t.ok(st('fexmac', 'Text') === 'off' && st('notproton-26.3', 'Text') === 'off',
         'a file that is no Mach-O is not installed anywhere');
  }

  // A value row's key is what our run script strips the prefix off. With no run script in
  // the launch the panel writes the stripped name itself, and the rows that hang off a
  // toggle have to read that toggle the same way the toggle is written.
  const PVALUES = JSON.stringify([
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', off: '', dep: '', d: '', cw: ['*'],
      rq: '/lib/libhud.dylib', ev: ['HUD=1'] },
    { k: 'NOTPROTON_ENV_HUD_POS', l: 'HUD position', on: '1', off: '', d: '',
      dep: 'NOTPROTON_HUD', ty: 'choice', ch: [{ v: 'tl', l: 'Top left' }] },
    { k: 'NOTPROTON_PRIVATE', l: 'Private', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ty: 'choice', ch: [{ v: 'x', l: 'Ex' }] },
  ]).replace(/"(\w+)":/g, '$1:');
  {
    const { render: PV, written: vwritten, files: vfiles } = panel(emit, form, liveList(PVALUES, ['fexmac']), { feats: PVALUES });
    const nodesFor = (tool, opts) =>
      walk(PV({ details: details(opts, { strCompatToolName: tool }) }));
    const labelsFor = (tool, opts) => nodesFor(tool, opts)
      .filter(x => x.props && x.props.label).map(x => x.props.label);
    const on = '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 %command%';
    const withPos = on.replace('/usr/bin/env ', '/usr/bin/env HUD_POS=tl ');

    t.ok(!labelsFor('fexmac', '').includes('HUD position'),
         'a row under a toggle stays hidden while the toggle is off');
    t.ok(labelsFor('fexmac', on).includes('HUD position'),
         'and appears once the toggle reads as on from the launch options');
    t.ok(!labelsFor('fexmac', '').includes('Private'),
         'a value row with a key of ours is not offered, having no run script to strip it');
    vwritten.length = 0;
    nodesFor('fexmac', on).find(x => x.props.label === 'HUD position')
      .props.onChange({ data: 'tl' });
    // A new assignment goes at the front of the run, as it does for every other row.
    t.ok(vwritten[0].opts === withPos,
         'picking a value writes the stripped name inside the env call');
    t.ok(nodesFor('fexmac', withPos)
           .find(x => x.props.label === 'HUD position').props.selectedOption === 'tl',
         'and reads it back from there');
    t.ok(nodesFor('notproton-26.3', 'NOTPROTON_HUD=1 NOTPROTON_ENV_HUD_POS=tl %command%')
           .find(x => x.props.label === 'HUD position').props.selectedOption === 'tl',
         'while under one of ours the key keeps its prefix');
    t.ok(!labelsFor('fexmac', on).includes('Launch Executable') &&
         labelsFor('notproton-26.3', '').includes('Launch Executable'),
         'Launch Executable is offered only for NotProton tools, since its wrapper needs the shell the launch hook runs');
    vfiles.push('/g/a.exe');
    nodesFor('notproton-26.3', '').find(x => x.props.children === 'Browse...').props.onClick();
    const picked = vwritten.at(-1).opts;
    const other = nodesFor('fexmac', picked);
    t.ok(JSON.stringify(other.filter(x => x.type === 'Button').map(x => x.props.children)) === '["Remove"]' &&
         other.some(x => x.props.label === 'Executable' && x.props.description === '/g/a.exe') &&
         !other.some(x => x.props.label === 'Start Executable From'),
         'a pick made under one of ours still shows on another tool, with only Remove');
    other.find(x => x.props.children === 'Remove').props.onClick();
    t.ok(vwritten.at(-1).opts === '', 'and Remove there takes the wrapper out');
  }

  const PBUTTONS = JSON.stringify([
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', off: '', dep: '', d: '', cw: ['*'],
      rq: '/lib/libhud.dylib', ev: ['HUD=1'] },
    { k: 'NOTPROTON_HUD_FOLDER', l: 'HUD presets', on: '1', off: '', dep: 'NOTPROTON_HUD', d: 'Saved layouts.',
      ba: [{ op: '/Users/x/presets' }], bl: ['Show'], ty: 'button' },
    { k: 'NOTPROTON_GUIDE', l: 'Guide', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ba: [{ op: 'https://example.com/guide', ow: 1 }], ty: 'button' },
    { k: 'NOTPROTON_GONE', l: 'Gone', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ba: [{ op: '/Users/x/gone' }], ty: 'button' },
    { k: 'NOTPROTON_PAIR', l: 'Pair', on: '1', off: '', dep: '', d: 'Two of them.', cw: ['*'],
      ba: [{ op: '/Users/x/presets' }, { op: 'https://example.com/pair', ow: 1 }], bl: ['Show', 'Help'], ty: 'button',
      tr: { fr: { bl: ['Montrer'] } } },
    { k: 'NOTPROTON_TOOLS', l: 'Tools', on: '1', off: '', dep: '', d: 'Three of them.', cw: ['*'],
      ba: [{ op: '/Users/x/presets' }, { r: 1 }, { r: 1 }], bl: ['Mods', 'Settings', 'Reset'], ty: 'button' },
    { k: 'NOTPROTON_FOUR', l: 'Four', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ba: [{ r: 1 }, { r: 1 }, { r: 1 }, { r: 1 }], bl: ['A', 'B', 'C', 'D'], ty: 'button' },
    { k: 'NOTPROTON_FIXED', l: 'Fixed', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ba: [{ r: 1 }], ty: 'button', ms: 1 },
    { k: 'NOTPROTON_UNDER_GONE', l: 'Under gone', on: '1', off: '', dep: 'NOTPROTON_GONE', d: '' },
    { k: 'NOTPROTON_UNDER_PRESETS', l: 'Under presets', on: '1', off: '', dep: 'NOTPROTON_HUD_FOLDER', d: '' },
  ]).replace(/"(\w+)":/g, '$1:');
  {
    const live = liveList(PBUTTONS, ['fexmac']);
    live.MSCXLive.r = { NOTPROTON_GONE: 0, NOTPROTON_TOOLS: 3 };
    const ran = [];
    live.MSCXSpecifyRoute = (r, a, x) => { ran.push(r + ' ' + a + ' ' + x); return Promise.resolve({ BSuccess: () => true }); };
    const { render: PB, written: bwritten, opened } = panel(emit, form, live, { feats: PBUTTONS });
    const on = 'NOTPROTON_HUD=1 %command%';
    const ns = opts => walk(PB({ details: details(opts) }));
    const field = (opts, label) => ns(opts).find(x => x.type === 'Field' && x.props.label === label);
    const pair = (opts, label) => ns(opts).find(x => x.type === 'Fragment' && Array.isArray(x.props.children)
                                                && x.props.children[0].props.label === label);
    const buttons = (opts, label) => walk(pair(opts, label) || field(opts, label)).filter(x => x.type === 'Button');
    const button = (opts, label) => buttons(opts, label)[0];
    t.ok(!field('', 'HUD presets') && !!field(on, 'HUD presets'),
         'a button under a toggle shows only while the toggle is on');
    t.ok(field(on, 'HUD presets').props.description === 'Saved layouts.' &&
         button(on, 'HUD presets').props.children === 'Show',
         'with its description and its own text on the button');
    t.ok(button('', 'Guide').props.children === 'Open', 'a button with no text of its own says Open');
    bwritten.length = 0;
    button(on, 'HUD presets').props.onClick();
    button('', 'Guide').props.onClick();
    t.ok(JSON.stringify(opened) === '["folder /Users/x/presets","page https://example.com/guide"]',
         'clicking opens the folder in Finder and the page in the browser');
    t.ok(bwritten.length === 0, 'and changes nothing in the launch options');
    t.ok(button('', 'Gone').props.disabled === true && button('', 'Guide').props.disabled === false,
         'a folder that is not there yet leaves its button greyed out');
    t.ok(!field('', 'Fixed'), 'a row whose missing files are all there is hidden');
    const row = (opts, label) => ns(opts).some(x => x.props && x.props.label === label);
    t.ok(row('', 'Under gone'), 'a row under a button row shows, even with its buttons greyed out');
    t.ok(!row('', 'Under presets') && row(on, 'Under presets'),
         'and one further down follows the toggle above the button row');

    const inline = (opts, label) => walk(field(opts, label)).some(x => x.type === 'div' && x.props.className === 'MSCXBtns');
    t.ok(inline('', 'Guide') && field('', 'Guide').props.inlineWrap === undefined,
         'one button sits beside the label');
    t.ok(inline('', 'Pair') && field('', 'Pair').props.inlineWrap === undefined
         && buttons('', 'Pair').map(b => b.props.children).join() === 'Show,Help',
         'and so do two');
    const tools = buttons('', 'Tools');
    t.ok(tools.map(b => b.props.children).join() === 'Mods,Settings,Reset', 'a row can hold three buttons, in order');
    t.ok(buttons('', 'Four').map(b => b.props.children).join() === 'A,B,C,D', 'or four');
    if (live.MSCXUI && live.MSCXUI.ct) {
      for (const label of ['Tools', 'Four']) {
        const [top, under] = pair('', label).props.children;
        const group = walk(under).find(x => x.type === 'ButtonGroup');
        t.ok(top.type === 'Field' && !walk(top).some(x => x.type === 'Button') && !!group && group.props.fullWidth === true
             && walk(group).filter(x => x.type === 'Button').length === buttons('', label).length,
             label + ': more than two buttons get a full-width row under the label, the way Steam shows presets');
      }
      t.ok(pair('', 'Tools').props.children[0].props.description === 'Three of them.',
           'with the description staying under the label, above the buttons');
    } else {
      for (const label of ['Tools', 'Four'])
        t.ok(field('', label).props.inlineWrap === 'shift-children-below' && !pair('', label),
             label + ": without Steam's full-width row, more than two buttons wrap under the label");
    }
    tools[0].props.onClick();
    tools[1].props.onClick();
    t.ok(opened[opened.length - 1] === 'folder /Users/x/presets'
         && JSON.stringify(ran) === '["NotProton.PluginRun#1 287700 NOTPROTON_TOOLS\\n1"]',
         'each opens its own folder, or asks NotProton to run its script for this game');
    t.ok(tools[0].props.disabled === false && tools[1].props.disabled === false && tools[2].props.disabled === true,
         'and each is greyed out on its own until it can be used');
    buttons('', 'Four')[3].props.onClick();
    t.ok(ran[ran.length - 1] === 'NotProton.PluginRun#1 287700 NOTPROTON_FOUR\n3', 'the fourth button says it is the fourth');
    const provider = walk(field('', 'Guide')).find(x => x.type === 'SettingsProvider');
    if (live.MSCXUI && live.MSCXUI.Si)
      t.ok(provider && provider.props.value.strButtonClassName === undefined && !!button('', 'Guide'),
           "inside Steam's settings section, the button keeps the modern button style");
    else
      t.ok(!provider && !!button('', 'Guide'), "without Steam's settings context, the button is drawn as it is");

    const french = { ...live, document: { documentElement: { lang: 'french' } } };
    const { render: PF } = panel(emit, form, french, { feats: PBUTTONS });
    const fr = walk(walk(PF({ details: details('') })).find(x => x.type === 'Field' && x.props.label === 'Pair'))
      .filter(x => x.type === 'Button').map(b => b.props.children).join();
    t.ok(fr === 'Montrer,Help', 'a translation can name only some buttons, and the rest keep their own text');
  }

  let r = nodes('');
  t.ok(toggles(r).length === 11 && sections(r).length === 7, 'automatic shows eleven toggles in seven sections');
  t.ok(r.filter(x => x.type === 'Dropdown').length === 3, 'three dropdowns');
  t.ok(!('label' in r.find(x => x.type === 'Dropdown').props), 'the backend dropdown carries no label column');

  r = nodes('CX_GRAPHICS_BACKEND=dxmt');
  t.ok(toggles(r).filter(l => l === 'DLSS').length === 1 && sections(r).includes('MetalFX') && sections(r).includes('DXMT'),
       'dxmt keeps one DLSS and keeps MetalFX and DXMT sections');
  r = nodes('CX_GRAPHICS_BACKEND=d3dmetal');
  t.ok(toggles(r).filter(l => l === 'DLSS').length === 1 && !sections(r).includes('MetalFX') && !sections(r).includes('DXMT'),
       'd3dmetal keeps one DLSS and hides MetalFX and DXMT sections');
  // Both flags are labeled DLSS, so a backend showing its own and its neighbor's
  // would put the same word on two rows.
  for (const b of ['', 'd3dmetal', 'dxmt', 'dxvk', 'wined3d']) {
    const ls = toggles(nodes(b ? 'CX_GRAPHICS_BACKEND=' + b : ''));
    t.ok(ls.filter(l => l === 'DLSS').length === (b === 'dxvk' || b === 'wined3d' ? 0 : 1),
         `${b || 'automatic'} shows DLSS at most once (${ls.join(',')})`);
  }
  // The row that writes the flag the chosen backend actually reads.
  const dlss = (b, key) => {
    written.length = 0;
    nodes('CX_GRAPHICS_BACKEND=' + b).find(x => x.props.label === 'DLSS').props.onChange(true);
    t.ok(last().includes(key + '=1'), `${b} DLSS writes ${key} (${last()})`);
  };
  dlss('d3dmetal', 'D3DM_ENABLE_METALFX');
  dlss('dxmt', 'DXMT_ENABLE_NVEXT');
  t.ok(nodes('CX_GRAPHICS_BACKEND=dxmt DXMT_ENABLE_NVEXT=1')
         .find(x => x.props.label === 'DLSS').props.checked === true,
       'the dxmt DLSS toggle reads as on from its argument');

  t.ok(nodes('CX_GRAPHICS_BACKEND=dxmt').find(x => x.type === 'Dropdown').props.selectedOption === 'dxmt',
       'the backend dropdown reflects the current value');
  t.ok(nodes('MTL_HUD_ENABLED=1').find(x => x.props.label === 'Metal HUD').props.checked === true,
       'a toggle reads as on from its argument');

  nodes('CX_GRAPHICS_BACKEND=dxmt').filter(x => x.type === 'Dropdown')[1].props.onChange({ data: '2.0' });
  t.ok(last().includes('metalSpatialUpscaleFactor=2.0'), 'the upscaler writes its factor');

  nodes('CX_GRAPHICS_BACKEND=dxmt').filter(x => x.type === 'Dropdown')[2].props.onChange({ data: '60' });
  t.ok(last().includes('preferredMaxFrameRate=60'), 'the frame rate limiter writes its FPS');

  nodes('CX_GRAPHICS_BACKEND=dxmt DXMT_CONFIG="d3d11.metalSpatialUpscaleFactor=2.0"').filter(x => x.type === 'Dropdown')[2].props.onChange({ data: '120' });
  t.ok(last().includes('metalSpatialUpscaleFactor=2.0') && last().includes('preferredMaxFrameRate=120'),
       'the frame rate limiter preserves upscale factor');

  nodes('CX_GRAPHICS_BACKEND=dxmt DXMT_CONFIG="d3d11.metalSpatialUpscaleFactor=2.0;d3d11.preferredMaxFrameRate=60"').filter(x => x.type === 'Dropdown')[2].props.onChange({ data: '' });
  t.ok(last().includes('metalSpatialUpscaleFactor=2.0') && !last().includes('preferredMaxFrameRate'),
       'turning off frame rate limiter keeps upscale factor');

  {
    const capped = { document: { documentElement: { lang: 'en' } },
                     MSCXDefaultsData: { rosetta: { DXMT_CONFIG: 'd3d11.preferredMaxFrameRate=60' }, fex: {} } };
    const { render: PC, written: cw } = panel(emit, form, capped);
    const fps = opts => walk(PC({ details: details(opts + ' %command%') }))
      .filter(x => x.type === 'Dropdown')[2];
    t.ok(fps('CX_GRAPHICS_BACKEND=dxmt').props.selectedOption === '60', 'a game shows the default frame rate');
    fps('CX_GRAPHICS_BACKEND=dxmt').props.onChange({ data: '' });
    const off = cw[cw.length - 1].opts;
    t.ok(off.includes('preferredMaxFrameRate=0'), `turning the limit off writes 0 over the default (${off})`);
    t.ok(fps(off.replace(/ ?%command%$/, '')).props.selectedOption === '', 'and reads back as off');
    fps('CX_GRAPHICS_BACKEND=dxmt DXMT_CONFIG="d3d11.preferredMaxFrameRate=0"').props.onChange({ data: '60' });
    t.ok(!cw[cw.length - 1].opts.includes('DXMT_CONFIG'), 'picking the default again drops the clause');
  }

  const fpsOptions = nodes('CX_GRAPHICS_BACKEND=dxmt').filter(x => x.type === 'Dropdown')[2]
    .props.rgOptions.map(o => o.data);
  t.ok(fpsOptions.join(',') === ',30,40,60,120,144', `the fps options are available (${fpsOptions.join(',')})`);

  // The section names the factor, so a label promising a resolution to go and set in
  // the game is the wording this replaced.
  const upscaler = nodes('CX_GRAPHICS_BACKEND=dxmt').find(x => x.type === 'Section' &&
    x.props.label.indexOf('MetalFX') === 0);
  t.ok(/Samples from the resolution the game is set to/.test(upscaler.props.label),
       'the upscaler section says where it samples from');
  const factors = nodes('CX_GRAPHICS_BACKEND=dxmt').filter(x => x.type === 'Dropdown')[1]
    .props.rgOptions.map(o => o.label);
  t.ok(factors.join(',') === 'Off,1.5x,1.72x,2x,3x', `the factors name themselves (${factors.join(',')})`);

  // The value is the name wine gives the library, which is lower case, and the label is
  // the name in a list of four the reader picks from.
  const backends = nodes('').find(x => x.type === 'Dropdown').props.rgOptions;
  t.ok(backends.map(o => o.label).join(',') === 'Automatic,D3DMetal,DXMT,DXVK,WineD3D',
       `the backends name themselves (${backends.map(o => o.label).join(',')})`);
  t.ok(backends.map(o => o.data).join(',') === ',d3dmetal,dxmt,dxvk,wined3d',
       'the backend values stay as the tool reads them');

  const root = P({ details: details('') });
  t.ok(root.props.className === 'MSCXPanel', 'the panel root carries its own class');
  const classes = nodes('').filter(x => x.type === 'Toggle').map(x => x.props.className);
  t.ok(classes.length === 11 && classes.every(c => c.split(' ').includes('MSCXRow')), 'every checkbox carries the row class');
  {
    const { render, written, globals } = panel(emit, form, undefined, { data: true });
    const display = opts => walk(render({ details: details(opts + ' %command% -novid') }))
      .find(x => x.type === 'Section' && x.props.label === 'Display');
    const notch = opts => walk(display(opts)).find(x => x.props.label === 'Invade Notch');
    const space = opts => walk(display(opts)).find(x => x.props.label === 'Use macOS Full Screen');
    const size = opts => walk(display(opts)).find(x => x.props.label === 'Full Screen Resolution');
    const rows = display('').props.children;
    t.ok(rows.map(x => x.type).join('|') === 'Toggle|Toggle|FieldDropdown' &&
         rows[0].props.className === 'MSCXRow' && rows[1].props.className === 'MSCXRow MSCXRowDesc' &&
         !rows[2].props.fieldClassName && !rows[2].props.transparentBackground,
         'Display uses the standard checkbox rows and resolution field directly');
    const graphics = walk(render({ details: details('NOTPROTON_GAME_SPACE=0 %command%') }))
      .find(x => x.type === 'Section' && x.props.label === 'Graphics');
    const labels = walk(graphics).map(x => x.props.label).filter(Boolean);
    t.ok(labels.includes('High Resolution') && labels.some(l => l.startsWith("Don't Scale Windows DPI")),
         'Graphics retains the upstream scaling controls even with native full screen off');
    const current = () => written.at(-1).opts.trim();
    t.ok(notch('').props.checked && notch('').props.description.includes('camera'), 'Invade Notch starts on with a camera warning');
    notch('').props.onChange(false);
    t.ok(current() === 'NOTPROTON_INVADE_NOTCH=0 %command% -novid', 'notch opt-out preserves unrelated options');
    notch('NOTPROTON_INVADE_NOTCH=0').props.onChange(true);
    t.ok(!current().includes('NOTPROTON_INVADE_NOTCH'), 'notch opt-in removes a redundant override');
    t.ok(!notch('NOTPROTON_GAME_SPACE=0'), 'notch row is hidden outside native full screen');
    t.ok(space('').props.checked && size('').props.selectedOption === 'auto', 'native full screen starts on Automatic');
    t.ok(size('').props.description.includes('maximum with High Resolution'),
         'Automatic explains how High Resolution affects the size');
    t.ok(size('').props.rgOptions.map(v => v.label.props.children).join('|') ===
         'Automatic|Maximum|3456 × 2234|3456 × 2160|1728 × 1117 (Default)|960 × 600',
         'the picker retains the descending list and the display default');
    size('').props.onChange({ data: '3456x2234' });
    t.ok(current() === 'NOTPROTON_FULLSCREEN_RESOLUTION=3456x2234 %command% -novid',
         'the picker stores a shell-safe size before the command');
    size('NOTPROTON_FULLSCREEN_RESOLUTION=3456x2234').props.onChange({ data: 'max' });
    t.ok(current() === 'NOTPROTON_FULLSCREEN_RESOLUTION=max %command% -novid', 'Maximum replaces the fixed size');
    t.ok(size('NOTPROTON_FULLSCREEN_RESOLUTION=max').props.description.includes('largest size on the main display'),
         'Maximum explains which display it follows');
    size('NOTPROTON_FULLSCREEN_RESOLUTION=max').props.onChange({ data: 'auto' });
    t.ok(!current().includes('NOTPROTON_FULLSCREEN_RESOLUTION') && current().endsWith('-novid'),
         'automatic removes an override and keeps the launch arguments');
    space('').props.onChange(false);
    t.ok(current() === 'NOTPROTON_GAME_SPACE=0 %command% -novid' && !size('NOTPROTON_GAME_SPACE=0'),
         'the opt-out hides the picker');
    space('NOTPROTON_GAME_SPACE=0').props.onChange(true);
    t.ok(!current().includes('NOTPROTON_GAME_SPACE'), 'turning the feature back on removes the opt-out');
    globals.MSCXLive = { r: {}, f: [], v: [], modes: [[1920, 1080, 1]] };
    const refreshed = size('NOTPROTON_FULLSCREEN_RESOLUTION=3456x2234').props;
    t.ok(refreshed.rgOptions.map(v => v.data).join() === 'auto,max,1920x1080' && refreshed.selectedOption === 'auto'
         && refreshed.description.includes('desktop resolution'),
         'reopening on another display refreshes the list and falls back for an unavailable size');
    delete globals.MSCXLive;
    const restored = size('NOTPROTON_FULLSCREEN_RESOLUTION=3456x2234').props;
    t.ok(restored.selectedOption === '3456x2234' && restored.description.includes('Overrides High Resolution'),
         'returning to that display restores the saved size');
  }
  const raw = o => nodes(o).find(x => x.props.label === 'Let Games Read Controllers Directly (May break Steam Input. Not recommended)');
  t.ok(sections(nodes('')).includes('Controllers') && raw('').props.checked === false,
       'controller hiding is on unless the game says otherwise');
  written.length = 0;
  nodes('').find(x => x.props.label === 'Disable hidraw').props.onChange(true);
  t.ok(last().trim() === 'NOTPROTON_DISABLE_HIDRAW=1 %command%', `hidraw (${last()})`);
  const dpi = o => nodes(o).find(x => x.props.label === "Don't Scale Windows DPI (Fixes games that only offer low resolutions when High Resolution is on)");
  t.ok(dpi('').props.checked === false && dpi('NOTPROTON_RETINA_DPI=0').props.checked === true, 'the DPI row reads the opt-out');
  written.length = 0;
  dpi('').props.onChange(true);
  t.ok(last().trim() === 'NOTPROTON_RETINA_DPI=0 %command%', `the DPI row writes the opt-out (${last()})`);
  written.length = 0;
  dpi('NOTPROTON_RETINA_DPI=0 WINEMSYNC=1').props.onChange(false);
  t.ok(last().trim() === 'WINEMSYNC=1 %command%', `turning the DPI row off removes it (${last()})`);
  const gm = o => nodes(o).find(x => x.props.label === 'Disable macOS Game Mode');
  const order = sections(nodes(''));
  t.ok(order.indexOf('Miscellaneous') > order.indexOf('Controllers') && order.indexOf('Miscellaneous') === order.indexOf('Launch') - 1,
       `Miscellaneous is the last section before Launch (${order})`);
  {
    const { render: PF } = panel(emit, form, undefined, { fexTools: ['notproton-fex'] });
    const fo = sections(walk(PF({ details: details('', { strCompatToolName: 'notproton-fex' }) })));
    t.ok(fo.indexOf('CPU') >= 0 && fo.indexOf('Graphics') === fo.indexOf('CPU') + 1 &&
         fo.indexOf('Miscellaneous') === fo.indexOf('Controllers') + 1 &&
         fo.indexOf('Miscellaneous') === fo.indexOf('Launch') - 1, `under FEX, CPU Emulation sits right above Graphics (${fo})`);
  }
  t.ok(gm('').props.checked === false && gm('NOTPROTON_GAME_MODE=0').props.checked === true, 'the Game Mode row reads the opt-out');
  written.length = 0;
  gm('').props.onChange(true);
  t.ok(last().trim() === 'NOTPROTON_GAME_MODE=0 %command%', `the Game Mode row writes the opt-out (${last()})`);
  written.length = 0;
  gm('NOTPROTON_GAME_MODE=0 WINEMSYNC=1').props.onChange(false);
  t.ok(last().trim() === 'WINEMSYNC=1 %command%', `turning the Game Mode row off removes it (${last()})`);
  {
    const ext = (o, id) => walk(P({ details: details(o + ' %command%', { unAppID: id }) }))
      .find(x => x.props && x.props.label === 'Assign External Drives a Drive Letter (Some game launchers will not install to a drive that does not have a drive letter)');
    t.ok(!ext('', 287700), 'a Steam game has no external drive row');
    t.ok(ext('', 3420702832) && ext('', 3420702832).props.checked === true,
         'a non-Steam game has the row, on by default');
    t.ok(ext('NOTPROTON_EXTERNAL_DRIVES=0', 3420702832).props.checked === false, 'the row reads the opt-out');
    written.length = 0;
    ext('', 3420702832).props.onChange(false);
    t.ok(last().trim() === 'NOTPROTON_EXTERNAL_DRIVES=0 %command%', `turning it off writes the opt-out (${last()})`);
    written.length = 0;
    ext('NOTPROTON_EXTERNAL_DRIVES=0 WINEMSYNC=1', 3420702832).props.onChange(true);
    t.ok(last().trim() === 'WINEMSYNC=1 %command%', `turning it back on removes it (${last()})`);
  }
  {
    const { render: PF, written: fw } = panel(emit, form, undefined, { fexTools: ['notproton-fex'] });
    const fl = () => (fw.length ? fw[fw.length - 1].opts : '');
    const ovl = (o, id, tool, R = PF) => walk(R({ details: details(o + ' %command%', { unAppID: id, strCompatToolName: tool }) }))
      .find(x => x.props && x.props.label === 'Enable Steam Overlay and Steam Input for non-Steam games');
    t.ok(!ovl('', 287700, 'notproton-fex'), 'a Steam game on FEX has no overlay row');
    t.ok(!ovl('', 3420702832, 'notproton-preview'), 'a non-Steam game on Rosetta has no overlay row');
    t.ok(ovl('', 3420702832, 'notproton-fex') && ovl('', 3420702832, 'notproton-fex').props.checked === false,
         'a non-Steam game on FEX has the row, off by default');
    t.ok(ovl('NOTPROTON_FEX_OVERLAY=1', 3420702832, 'notproton-fex').props.checked === true, 'the row reads its flag');
    fw.length = 0;
    ovl('', 3420702832, 'notproton-fex').props.onChange(true);
    t.ok(fl().trim() === 'NOTPROTON_FEX_OVERLAY=1 %command%', `turning it on writes the flag (${fl()})`);
    fw.length = 0;
    ovl('NOTPROTON_FEX_OVERLAY=1 WINEMSYNC=1', 3420702832, 'notproton-fex').props.onChange(false);
    t.ok(fl().trim() === 'WINEMSYNC=1 %command%', `turning it off removes it (${fl()})`);
  }
  written.length = 0;
  raw('').props.onChange(true);
  t.ok(last().trim() === 'NOTPROTON_RAW_CONTROLLERS=1 %command%', `the controller row writes its flag (${last()})`);
  t.ok(raw('NOTPROTON_RAW_CONTROLLERS=1').props.checked === true, 'the controller row reads its flag');
  written.length = 0;
  raw('NOTPROTON_RAW_CONTROLLERS=1 WINEMSYNC=1').props.onChange(false);
  t.ok(last().trim() === 'WINEMSYNC=1 %command%', `turning the controller row off removes its flag (${last()})`);
  const css = nodes('').filter(x => x.type === 'style');
  t.ok(css.length === 1 && css[0].props.children.includes('.MSCXPanel .MSCXRow{'),
       'the panel carries one stylesheet defining the row rule');
  t.ok(css[0].props.children.includes('.MSCXPanel .MSCXRowDesc>:last-child{flex-basis:100%}'),
       'and the rule that drops a description onto its own line');

  const FEATS = JSON.stringify([
    { k: 'NOTPROTON_ALPHA', l: 'Alpha', on: '1', off: '', dep: '', d: '' },
    { k: 'NOTPROTON_BETA', l: 'Beta', on: '1', off: '0', dep: '', d: 'Why Beta.' },
    { k: 'NOTPROTON_BETA_SUB', l: 'Beta: extra', on: '1', off: '0',
      dep: 'NOTPROTON_BETA', d: '' },
  ]).replace(/"(\w+)":/g, '$1:');

  t.ok(!sections(nodes('')).includes('Developer'),
       'no plugins means no Developer section');
  // rows.length && <jsx> puts a stray "0" on the page when there are no rows.
  const hasZero = n => {
    if (n === 0) return true;
    if (!n || typeof n !== 'object') return false;
    if (Array.isArray(n)) return n.some(hasZero);
    if (typeof n.type === 'function') return hasZero(n.type(n.props));
    return !!(n.props && n.props.children) && hasZero(n.props.children);
  };
  t.ok(hasZero({ props: { children: [1 && 'x', 0 && 'y'] } }),
       'the stray-zero scanner finds a zero when there is one');
  t.ok(!hasZero(P({ details: details('') })),
       'no plugins renders nothing rather than a literal 0');

  const PICKY = JSON.stringify([
    { k: 'NOTPROTON_FEXONLY', l: 'FEX only', on: '1', off: '', dep: '', d: '',
      cw: ['notproton-fex*'] },
    { k: 'NOTPROTON_FEXSUB', l: 'FEX sub', on: '1', off: '', dep: 'NOTPROTON_FEXONLY', d: '' },
    { k: 'NOTPROTON_QUIET', l: 'Said nothing', on: '1', off: '', dep: '', d: '' },
    { k: 'NOTPROTON_ANY', l: 'Anywhere', on: '1', off: '', dep: '', d: '', cw: ['*'] },
    { k: 'NOTPROTON_NAMED', l: 'Named', on: '1', off: '', dep: '', d: '',
      cw: ['notproton-26.3'] },
    { k: 'NOTPROTON_BYFLAV', l: 'By flavor', on: '1', off: '', dep: '', d: '', cw: ['fex'] },
  ]).replace(/"(\w+)":/g, '$1:');
  const labelsFor = (tool, opts) => {
    const { render: PP } = panel(emit, form, undefined,
                                 { feats: PICKY, fexTools: ['notproton-fex'] });
    return walk(PP({ details: details(opts, { strCompatToolName: tool }) }))
      .filter(x => x.props && x.props.label).map(x => x.props.label);
  };
  t.ok(!labelsFor('notproton-26.3', '').includes('FEX only'),
       'a row for another tool is not shown');
  t.ok(labelsFor('notproton-fex-rosetta', '').includes('FEX only'),
       'and is shown on one its pattern matches');
  t.ok(labelsFor('notproton-26.3', '').includes('Named'), 'an exact name matches too');
  t.ok(labelsFor('notproton-fex', '').includes('By flavor')
       && !labelsFor('notproton-26.3', '').includes('By flavor'),
       'a flavor matches the tools that run that layer and no others');
  t.ok(labelsFor('notproton-fex', '').includes('Anywhere')
       && labelsFor('notproton-26.3', '').includes('Anywhere'),
       'a bare star is shown on every tool');
  t.ok(labelsFor('notproton-26.3', '').includes('Said nothing')
       && labelsFor('notproton-fex', '').includes('Said nothing'),
       'a row that says nothing shows on Rosetta and FEX');
  t.ok(!labelsFor('notproton-26.3', 'NOTPROTON_FEXONLY=1 %command%').includes('FEX sub'),
       'a sub-option of a filtered row goes with it, whatever the launch options say');
  {
    const CHAIN = JSON.stringify([
      { k: 'NOTPROTON_ROOT', l: 'Root', on: '1', off: '', dep: '', d: '', cw: ['fex'] },
      { k: 'NOTPROTON_KID', l: 'Kid', on: '1', off: '', dep: 'NOTPROTON_ROOT', d: '' },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PC } = panel(emit, form, undefined,
                                 { feats: CHAIN, fexTools: ['notproton-fex'] });
    const shown = tool => walk(PC({ details: details('NOTPROTON_ROOT=1 %command%',
                                                     { strCompatToolName: tool }) }))
      .filter(x => x.props && x.props.label).map(x => x.props.label);
    t.ok(shown('notproton-fex').includes('Kid'), 'a child takes its parent\'s answer');
    t.ok(!shown('notproton-26.3').includes('Kid'),
         'and is gone where the parent is, rather than defaulting on its own');
  }

  // Lines that only appear once the row is on.
  const KEYS = JSON.stringify([
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', off: '', dep: '', d: 'Draws a HUD.',
      dn: ['Ctrl+Opt+H hides it.', 'Ctrl+Opt+G draws the graph.'] },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PK } = panel(emit, form, undefined, { feats: KEYS });
  const hud = opts => walk(PK({ details: details(opts) }))
    .find(x => x.props && x.props.label === 'Hud');
  const text = n => typeof n === 'string' ? n
    : !n || typeof n !== 'object' ? ''
    : [].concat(n.props && n.props.children).map(text).join('|');

  t.ok(hud('').props.description === 'Draws a HUD.',
       'an off row shows its description alone');
  t.ok(text(hud('NOTPROTON_HUD=1 %command%').props.description)
       === 'Draws a HUD.|Ctrl+Opt+H hides it.|Ctrl+Opt+G draws the graph.',
       'and an on row shows the extra lines under it, in order');

  // A slider given values instead of a range snaps to them, and a row can hang off one
  // holding a value at all -- which is what makes a sub-option of a dropdown or slider work.
  const LADDER = JSON.stringify([
    { k: 'NOTPROTON_ENV_HZ', l: 'Target', on: '1', off: '', dep: '', d: 'Rate.',
      ty: 'slider', df: 'off',
      ch: [{ v: 'off', l: 'Off' }, { v: '30', l: '30 Hz' }, { v: '60', l: '60 Hz' }] },
    { k: 'NOTPROTON_ENV_MODE', l: 'Mode', on: '1', off: '', dep: 'NOTPROTON_ENV_HZ', d: '',
      ty: 'choice', ch: [{ v: 'attime', l: 'Scheduled' }] },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PL, written: lwritten } = panel(emit, form, undefined, { feats: LADDER });
  const lnodes = opts => walk(PL({ details: details(opts) }));
  const snap = opts => lnodes(opts).find(x => x.type === 'SnapSlider');

  t.ok(snap('') !== undefined, 'a slider with values renders as a snapping slider');
  t.ok(snap('').props.rValues.join(',') === 'off,30,60',
       'stepping through the declared values');
  t.ok(snap('').props.value === 'off', 'an unset key sits at the declared default');
  t.ok(snap('NOTPROTON_ENV_HZ=60 %command%').props.value === '60',
       'a launch option picks its notch');
  // vr() logs an error of its own and jumps to the first value when it cannot find one.
  t.ok(snap('NOTPROTON_ENV_HZ=57 %command%').props.value === 'off',
       'a value that is not on the ladder falls back to the default');
  t.ok(snap('').props.renderValue('30') === '30 Hz', 'the notch reads as its label');
  t.ok(snap('').props.notchCount === 3 && snap('').props.notchTicksVisible === true,
       'a tick is drawn for every value');
  t.ok(snap('').props.notchLabels.map(n => n.notchIndex + ':' + n.label).join(',')
       === '0:Off,1:30 Hz,2:60 Hz',
       'each tick carries its own label, matched by notch index');
  lwritten.length = 0;
  snap('').props.onChangeComplete('30');
  t.ok(lwritten[0].opts === 'HZ=30 %command%', 'moving it writes the value under its own name');
  t.ok(snap('HZ=60 %command%').props.value === '60', 'which reads back');
  lwritten.length = 0;
  snap('NOTPROTON_ENV_HZ=60 %command%').props.onChangeComplete('30');
  t.ok(lwritten[0].opts === 'HZ=30 %command%', 'and replaces an old NOTPROTON_ENV_ save');
  lwritten.length = 0;
  snap('NOTPROTON_ENV_HZ=30 %command%').props.onChangeComplete('off');
  t.ok(lwritten[0].opts === '', 'and sliding back to the default clears the key');

  const labels = opts => lnodes(opts).filter(x => x.props && x.props.label)
                                     .map(x => x.props.label);
  t.ok(!labels('').includes('Mode'),
       'a row under a value-holding parent is hidden while that parent is on Default');
  t.ok(labels('NOTPROTON_ENV_HZ=30 %command%').includes('Mode'),
       'and appears once the parent holds a value');
  t.ok(lnodes('NOTPROTON_ENV_HZ=30 %command%')
         .find(x => x.props.label === 'Mode').props.indentLevel === 1,
       'indented under it');
  // The parent is itself hidden with FrameScope off, so the child cannot outlive it.
  const DEEP = JSON.stringify([
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', off: '', dep: '', d: '' },
    { k: 'NOTPROTON_ENV_HZ', l: 'Target', on: '1', off: '', dep: 'NOTPROTON_HUD', d: '',
      ty: 'slider', df: 'off',
      ch: [{ v: 'off', l: 'Off' }, { v: '30', l: '30 Hz' }] },
    { k: 'NOTPROTON_ENV_MODE', l: 'Mode', on: '1', off: '', dep: 'NOTPROTON_ENV_HZ', d: '',
      ty: 'choice', ch: [{ v: 'attime', l: 'Scheduled' }] },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PD } = panel(emit, form, undefined, { feats: DEEP });
  const dlabels = opts => walk(PD({ details: details(opts) }))
    .filter(x => x.props && x.props.label).map(x => x.props.label);
  t.ok(!dlabels('NOTPROTON_ENV_HZ=30 %command%').includes('Target')
       && !dlabels('NOTPROTON_ENV_HZ=30 %command%').includes('Mode'),
       'a whole chain stays hidden while the row at the top of it is off');
  t.ok(dlabels('NOTPROTON_HUD=1 NOTPROTON_ENV_HZ=30 %command%').includes('Mode'),
       'and the chain appears once the top is on');
  t.ok(walk(PD({ details: details('NOTPROTON_HUD=1 NOTPROTON_ENV_HZ=30 %command%') }))
         .find(x => x.props.label === 'Mode').props.indentLevel === 2,
       'a sub-option of a sub-option indents twice');

  const GROUPED = JSON.stringify([
    { k: 'NOTPROTON_LOOSE', l: 'Loose', on: '1', off: '', dep: '', d: '' },
    { k: 'NOTPROTON_Z1', l: 'Z one', on: '1', off: '', dep: '', d: '', gr: 'Zeta' },
    { k: 'NOTPROTON_A1', l: 'A one', on: '1', off: '', dep: '', d: '', gr: 'Alpha pack' },
    { k: 'NOTPROTON_A1_SUB', l: 'A sub', on: '1', off: '', dep: 'NOTPROTON_A1', d: '' },
    { k: 'NOTPROTON_Z2', l: 'Z two', on: '1', off: '', dep: '', d: '', gr: 'Zeta' },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PG } = panel(emit, form, undefined, { feats: GROUPED });
  const gsections = opts => walk(PG({ details: details(opts) })).filter(x => x.type === 'Section');
  const gunder = (opts, label) => {
    const s = gsections(opts).find(x => x.props.label === label);
    return s ? walk(s).filter(x => x.type === 'ToggleField').map(x => x.props.label) : [];
  };
  t.ok(gsections('').map(x => x.props.label).filter(l => ['Developer', 'Alpha pack', 'Zeta'].includes(l))
         .join(',') === 'Developer,Alpha pack,Zeta',
       'each group gets its own section after Developer, sorted by name');
  t.ok(gunder('', 'Developer').join(',') === 'Loose',
       'a row without a group stays under Developer');
  t.ok(gunder('', 'Zeta').join(',') === 'Z one,Z two',
       'a group keeps its rows in file order');
  t.ok(gunder('NOTPROTON_A1=1 %command%', 'Alpha pack').join(',') === 'A one,A sub',
       'a row that depends on a grouped one sits in its parent\'s group');
  const ONLY = JSON.stringify([{ k: 'NOTPROTON_Z1', l: 'Z one', on: '1', off: '', dep: '', d: '', gr: 'Zeta' }])
    .replace(/"(\w+)":/g, '$1:');
  const { render: PO } = panel(emit, form, undefined, { feats: ONLY });
  t.ok(!walk(PO({ details: details('') })).some(x => x.type === 'Section' && x.props.label === 'Developer')
       && walk(PO({ details: details('') })).some(x => x.type === 'Section' && x.props.label === 'Zeta'),
       'with every plugin in a group there is no empty Developer section');
  {
    const GB = JSON.stringify([
      { k: 'NOTPROTON_VK', l: 'Vulkan driver', on: '1', off: '', dep: '', d: '', gb: 'auto dxvk wined3d' },
      { k: 'NOTPROTON_VK_SUB', l: 'Vulkan sub', on: '1', off: '', dep: 'NOTPROTON_VK', d: '' },
      { k: 'NOTPROTON_LOOSE', l: 'Loose', on: '1', off: '', dep: '', d: '' },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PB, written: bwritten } = panel(emit, form, undefined, { feats: GB });
    const bunder = (opts, label) => {
      const s = walk(PB({ details: details(opts) })).find(x => x.type === 'Section' && x.props.label === label);
      return s ? walk(s).filter(x => x.type === 'ToggleField' || x.type === 'Toggle').map(x => x.props.label) : [];
    };
    const gbox = opts => walk(walk(PB({ details: details(opts) })).find(x => x.type === 'Section' && x.props.label === 'Graphics'));
    t.ok(gbox('').some(x => x.type === 'Toggle' && x.props.label === 'Vulkan driver' && x.props.className === 'MSCXRow')
         && !gbox('').some(x => x.type === 'ToggleField'),
         'in Graphics it is a checkbox like the rows around it');
    gbox('').find(x => x.props.label === 'Vulkan driver').props.onChange(true);
    t.ok(/NOTPROTON_VK=1/.test(bwritten.length ? bwritten[bwritten.length - 1].opts : ''), 'and ticking it turns it on');
    t.ok(bunder('', 'Graphics').includes('Vulkan driver') && !bunder('', 'Developer').includes('Vulkan driver'),
         'a row with graphics backends sits in Graphics, not Developer');
    t.ok(bunder('CX_GRAPHICS_BACKEND=dxvk %command%', 'Graphics').includes('Vulkan driver'),
         'it shows for a backend it lists');
    t.ok(!bunder('CX_GRAPHICS_BACKEND=d3dmetal %command%', 'Graphics').includes('Vulkan driver')
         && !bunder('CX_GRAPHICS_BACKEND=dxmt %command%', 'Graphics').includes('Vulkan driver'),
         'and not for one it does not');
    t.ok(bunder('NOTPROTON_VK=1 CX_GRAPHICS_BACKEND=dxvk %command%', 'Graphics').includes('Vulkan sub')
         && !bunder('NOTPROTON_VK=1 CX_GRAPHICS_BACKEND=dxmt %command%', 'Graphics').includes('Vulkan sub'),
         'its sub-options follow it');
    t.ok(bunder('', 'Developer').join(',') === 'Loose', 'other rows stay under Developer');
  }
  const SUB = JSON.stringify([
    { k: 'NOTPROTON_SUB_B', l: 'B one', on: '1', off: '', dep: '', d: '', gr: 'Pack / Beta' },
    { k: 'NOTPROTON_SUB_P', l: 'P one', on: '1', off: '', dep: '', d: '', gr: 'Pack' },
    { k: 'NOTPROTON_SUB_A', l: 'A one', on: '1', off: '', dep: '', d: '', gr: 'Pack / Alpha' },
    { k: 'NOTPROTON_SUB_G', l: 'G one', on: '1', off: '', dep: '', d: '', gr: 'Pack / Beta / Gamma' },
    { k: 'NOTPROTON_SUB_E', l: 'E one', on: '1', off: '', dep: '', d: '', gr: 'Pack / Delta / Epsilon' },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PS } = panel(emit, form, undefined, { feats: SUB });
  const pack = walk(PS({ details: details('') })).find(x => x.type === 'Section' && x.props.label === 'Pack');
  t.ok(pack && walk(pack).filter(x => x.type === 'ToggleField' || /^MSCXSub/.test(x.props.className))
         .map(x => x.props.label || x.props.children).join(',')
         === 'P one,Alpha,A one,Beta,B one,Gamma,G one,Delta,Epsilon,E one',
       'A / B / C nests as a section, a heading and a smaller heading');
  t.ok(!walk(PS({ details: details('') })).some(x => x.type === 'Section' && /\//.test(x.props.label)),
       'no section is named after a whole A / B path');
  const SAME = JSON.stringify([
    { k: 'NOTPROTON_SAME_A', l: 'One', on: '1', off: '', dep: '', d: '', gr: 'Pack / Beta' },
    { k: 'NOTPROTON_SAME_B', l: 'Two', on: '1', off: '', dep: '', d: '', gr: 'pack/beta' },
    { k: 'NOTPROTON_SAME_C', l: 'Three', on: '1', off: '', dep: '', d: '', gr: ' PACK  ' },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PM } = panel(emit, form, undefined, { feats: SAME });
  const same = walk(PM({ details: details('') })).filter(x => x.type === 'Section' && /pack/i.test(x.props.label));
  t.ok(same.length === 1 && same[0].props.label === 'Pack'
       && walk(same[0]).filter(x => x.type === 'ToggleField' || /^MSCXSub/.test(x.props.className))
         .map(x => x.props.label || x.props.children).join(',') === 'Three,Beta,One,Two',
       'group names match regardless of case and spacing, spelled as the first row has it');
  const HID = JSON.stringify([
    { k: 'NOTPROTON_HID_P', l: 'Parent', on: '1', off: '', dep: '', d: '', gr: 'Other' },
    { k: 'NOTPROTON_HID_X', l: 'X', on: '1', off: '', dep: '', d: '', gr: 'Pack' },
    { k: 'NOTPROTON_HID_K', l: 'Kid', on: '1', off: '', dep: 'NOTPROTON_HID_P', d: '', gr: 'Pack / Beta' },
    { k: 'NOTPROTON_HID_S', l: 'Solo kid', on: '1', off: '', dep: 'NOTPROTON_HID_P', d: '', gr: 'Solo' },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PH } = panel(emit, form, undefined, { feats: HID });
  const hidden = opts => walk(PH({ details: details(opts) }));
  const subs = opts => hidden(opts).filter(x => /^MSCXSub/.test(x.props.className)).map(x => x.props.children);
  t.ok(!subs('').includes('Beta'), 'a heading whose rows are all hidden is left out');
  t.ok(subs('NOTPROTON_HID_P=1 %command%').includes('Beta'), 'and comes back when they show');
  t.ok(!hidden('').some(x => x.type === 'Section' && x.props.label === 'Solo'),
       'so is a section whose rows are all hidden');

  {
    const REC = [
      { k: 'NOTPROTON_R1', l: 'Fix one', on: '1', off: '', dep: '', d: 'it crashes at the title', gr: 'MacGameFix', nf: ['287700 It crashes at the title.'] },
      { k: 'NOTPROTON_R2', l: 'Fix two', on: '1', off: '', dep: '', d: 'Plays the videos.', gr: 'MacGameFix', nf: ['287700'] },
      { k: 'NOTPROTON_R3', l: 'Loose fix', on: '1', off: '', dep: '', d: '', nf: ['287700'] },
      { k: 'NOTPROTON_ELSE', l: 'For another game', on: '1', off: '', dep: '', d: '', nf: ['631510'] },
      { k: 'NOTPROTON_NICE', l: 'Nice to have', on: '1', off: '', dep: '', d: '', gr: 'MacGameFix', im: ['287700 Videos show.'] },
    ];
    const ready = Object.fromEntries(REC.map(f => [f.k, 1]));
    const sent = [];
    const live = { s: 0, h: 0, r: ready, f: REC, v: [], x: {}, y: {} };
    const rglobals = { document: { documentElement: { lang: 'en' } }, MSCXLive: live,
                       MSCXSpecifyRoute: (r, a, x) => { sent.push({ r, a, x }); return Promise.resolve(); } };
    const { render: PR, written: rwritten } = panel(emit, form, rglobals);
    const rec = opts => walk(PR({ details: details(opts) }))
      .find(x => x.type === 'Section' && x.props.label === 'Fixes for This Game');
    const rtext = node => walk(node).flatMap(x => [x.props.label]
      .concat(walk(x.props.description).map(y => y.props.children), [x.props.children]))
      .filter(x => typeof x === 'string');
    const rbtn = (opts, label) => walk(rec(opts)).find(x => x.type === 'Button' && x.props.children === label);
    t.ok(rec('') && rtext(rec('')).includes('Fixes for this game are available')
         && walk(rec('')).some(x => x.type === 'Field'),
         'a game with fixes it is known to need gets the banner');
    t.ok(rtext(rec('')).includes('MacGameFix: Fix one') && rtext(rec('')).includes('MacGameFix: Fix two')
         && rtext(rec('')).includes('Loose fix'),
         'which names every fix, under its group');
    t.ok(rtext(rec('')).indexOf('It crashes at the title.') === rtext(rec('')).indexOf('MacGameFix: Fix one') + 1,
         'with what the plugin says it fixes in this game under it');
    t.ok(!rtext(rec('')).some(x => x.includes('For another game')),
         'and none recommended for another game');
    const need = rtext(rec('')).findIndex(x => x.startsWith('Do you want to enable these fixes?'));
    const also = rtext(rec('')).findIndex(x => x.startsWith('There are also fixes'));
    t.ok(need >= 0 && also > need && rtext(rec('')).indexOf('MacGameFix: Nice to have') > also
         && rtext(rec('')).includes('Videos show.'),
         'a fix that only improves the game is listed after the needed ones, under its own sentence');
    const rrow = (opts, l) => walk(PR({ details: details(opts) }))
      .find(x => x.type === 'ToggleField' && x.props.label === l);
    const rtag = (opts, l) => rrow(opts, l).props.className === 'MSCXNeedRow';
    const rline = (opts, l, s) => walk(rrow(opts, l).props.description)
      .some(x => x.props && x.props.children === s);
    const rneed = 'This game may not work correctly without this fix';
    const rwhy = (opts, l) => rline(opts, l, rneed + ': It crashes at the title.');
    t.ok(rtag('', 'Fix one') && rwhy('', 'Fix one'),
         'a needed fix that is off is marked on its own row, in the banner\'s words, with the reason');
    t.ok(rtag('', 'Fix two') && rline('', 'Fix two', rneed + '.'),
         'and without a reason when the plugin gives none');
    t.ok(!rline('', 'Fix one', 'it crashes at the title'),
         'a description that only repeats the reason is left out');
    t.ok(walk(rrow('', 'Fix two').props.description)
           .some(x => x.props && x.props.className === 'MSCXRecGap' && x.props.children === 'Plays the videos.'),
         'any other description follows on its own line, set apart');
    t.ok(!rtag('', 'Nice to have') && !rtag('', 'For another game'),
         'a fix that only improves the game, or is for another game, is not marked');
    t.ok(rline('', 'Nice to have', "This fix isn't needed to run the game, but may fix issues with it: Videos show."),
         'a fix that only improves the game says so in the banner\'s words');
    t.ok(!rline('', 'For another game', rneed + '.'), 'one for another game says nothing');
    {
      // NotProton's own text stays English in French, so only the plugin's reasons change.
      const TR = REC.map(f => f.k === 'NOTPROTON_R1' ? { ...f, tr: { fr: { nf: { 287700: 'Il plante sur l’écran titre.' } } } }
        : f.k === 'NOTPROTON_NICE' ? { ...f, tr: { fr: { im: { 287700: 'Les vidéos s’affichent.' } } } } : f);
      const fglobals = { ...rglobals, document: { documentElement: { lang: 'french' } }, MSCXLive: { ...live, f: TR } };
      const { render: PF } = panel(emit, form, fglobals);
      const fx = walk(PF({ details: details('') })).find(x => x.type === 'Section' && x.props.label === 'Fixes for This Game');
      t.ok(rtext(fx).includes('Il plante sur l’écran titre.') && rtext(fx).includes('Les vidéos s’affichent.')
           && !rtext(fx).includes('It crashes at the title.'),
           'a translated reason replaces the plugin\'s own, matched by game');
    }
    t.ok(!rtag('NOTPROTON_R1=1 %command%', 'Fix one') && !rwhy('NOTPROTON_R1=1 %command%', 'Fix one'),
         'the mark goes once the fix is on');
    rwritten.length = 0;
    rbtn('', 'Apply').props.onClick();
    t.ok(rwritten.length === 1 && ['NOTPROTON_R1=1', 'NOTPROTON_R2=1', 'NOTPROTON_R3=1', 'NOTPROTON_NICE=1']
           .every(k => rwritten[0].opts.includes(k)) && !rwritten[0].opts.includes('NOTPROTON_ELSE'),
         'Apply turns on exactly the fixes it names');
    t.ok(!rtext(rec('NOTPROTON_R1=1 %command%')).includes('MacGameFix: Fix one')
         && rtext(rec('NOTPROTON_R1=1 %command%')).includes('MacGameFix: Fix two'),
         'a fix already on is not offered again');
    const only = rtext(rec('NOTPROTON_R1=1 NOTPROTON_R2=1 NOTPROTON_R3=1 %command%'));
    t.ok(only.some(x => x.startsWith("These fixes aren't needed to run the game"))
         && !only.some(x => x.startsWith('Do you want to enable these fixes?') || x.startsWith('There are also')),
         'with only fixes that improve the game left, the banner says so on its own');
    t.ok(!rec('NOTPROTON_R1=1 NOTPROTON_R2=1 NOTPROTON_R3=1 NOTPROTON_NICE=1 %command%'),
         'with every fix on there is no banner');
    rbtn('', 'Dismiss').props.onClick();
    t.ok(sent.length === 1 && sent[0].r === 'NotProton.DismissFixes#1' && sent[0].a === 287700
         && sent[0].x === 'NOTPROTON_R1\nNOTPROTON_R2\nNOTPROTON_R3\nNOTPROTON_NICE',
         'Dismiss saves the fixes it named for this game');
    t.ok(!rec(''), 'and the banner goes');
    t.ok(rtag('', 'Fix one'), 'but the row keeps its mark');
    const rhide = (opts, l) => walk(rrow(opts, l).props.description)
      .find(x => x.props && x.props.className === 'MSCXNeedHide');
    t.ok(rhide('', 'Fix two') && rhide('', 'Fix two').props.children === 'Dismiss'
         && rhide('', 'Nice to have'),
         'a marked row has a Dismiss of its own');
    let stopped = 0;
    rhide('', 'Fix two').props.onClick({ stopPropagation: () => stopped++, preventDefault: () => {} });
    t.ok(sent.length === 2 && sent[1].r === 'NotProton.DismissMark#1' && sent[1].a === 287700
         && sent[1].x === 'NOTPROTON_R2' && stopped === 1,
         'which saves that row for this game without reaching the toggle');
    t.ok(!rtag('', 'Fix two') && !rline('', 'Fix two', rneed + '.') && rtag('', 'Fix one'),
         'and only that row loses its mark');
    rglobals.MSCXFixNotices = 2;
    t.ok(!rtag('', 'Fix one') && !rline('', 'Nice to have', "This fix isn't needed to run the game, but may fix issues with it: Videos show."),
         'marks turned off in Settings show on no row');
    rglobals.MSCXFixNotices = 0;
    live.x = {};
    rglobals.MSCXFixNotices = 1;
    t.ok(!rec('') && rtag('', 'Fix one'), 'the alert turned off in Settings is gone, the marks stay');
    rglobals.MSCXFixNotices = 0;
    t.ok(rec(''), 'and comes back when it is turned on');
    live.x = { 287700: ['NOTPROTON_R1', 'NOTPROTON_R2', 'NOTPROTON_R3', 'NOTPROTON_NICE'] };
    live.f = REC.concat([{ k: 'NOTPROTON_R4', l: 'Fix four', on: '1', off: '', dep: '', d: '',
                           gr: 'MacGameFix', nf: ['287700'] }]);
    live.r = { ...ready, NOTPROTON_R4: 1 };
    t.ok(rec('') && rtext(rec('')).includes('MacGameFix: Fix four') && !rtext(rec('')).includes('Loose fix'),
         'a fix added later brings it back with only that fix');
    const { render: PN } = panel(emit, form, undefined, { feats: JSON.stringify(REC).replace(/"(\w+)":/g, '$1:') });
    t.ok(!walk(PN({ details: details('') })).some(x => x.type === 'Section' && x.props.label === 'Fixes for This Game'),
         'without the live list, which holds what was dismissed, there is no banner');
  }

  const { render: PF } = panel(emit, form, undefined,
                              { ready: '{"NOTPROTON_ALPHA":0}', feats: FEATS });
  const fnodes = opts => walk(PF({ details: details(opts) }));
  const frows = opts => fnodes(opts).filter(x => x.type === 'ToggleField');
  const grows = opts => fnodes(opts).filter(x => x.type === 'Toggle');
  const flabels = opts => frows(opts).map(x => x.props.label);
  const alpha = o => frows(o).find(x => x.props.label.startsWith('Alpha'));

  t.ok(fnodes('').filter(x => x.type === 'Section')
         .some(x => x.props.label === 'Developer'),
       'plugins add a Developer section');
  // y4 is the theme's ToggleField, the switch Steam's own settings rows use. Yh is
  // DialogCheckbox, which nothing in Steam's UI renders any more.
  t.ok(frows('').length > 0 && frows('').every(x => x.type === 'ToggleField'),
       'Developer rows render as toggles, not checkboxes');
  t.ok(grows('').length > 0,
       'the Graphics and Controllers rows keep the checkbox they always had');
  t.ok(!flabels('').some(l => l.startsWith('Beta:')),
       'a dependent row stays hidden while its parent is off');
  t.ok(flabels('NOTPROTON_BETA=1 %command%').some(l => l.startsWith('Beta:')),
       'a dependent row appears once its parent is on');
  t.ok(!flabels('NOTPROTON_BETA=0 %command%').some(l => l.startsWith('Beta:')),
       'a parent at its off value does not count as on');
  t.ok(alpha('') && alpha('').props.disabled === true,
       'a plugin whose assets are missing renders disabled');
  t.ok(alpha('').props.label.endsWith('(Not Installed)'),
       'it says why it cannot be used');
  t.ok(alpha('NOTPROTON_ALPHA=1 %command%').props.checked === false,
       'a stale launch option does not show it as on');
  t.ok(frows('').filter(x => x.props.disabled === true).length === 1,
       'only that one is disabled');
  t.ok(frows('').find(x => x.props.label === 'Beta').props.disabled === false,
       'a plugin with no readiness entry stays enabled');
  // The ToggleField lays out label, description and the switch itself, so a Developer
  // row carries no class of ours -- the row CSS used to wrap the control onto its own
  // line, which is what made the switch sit under the description.
  t.ok(frows('').every(x => x.props.className === undefined),
       'Developer rows bring no styling of their own');
  // Without this provider BARREL.m resolves to a bare fallback that ignores layout,
  // description and the fixed-width container -- which is what TODO 19 was chasing.
  t.ok(fnodes('').some(x => x.type === 'FieldProvider'),
       'the Developer section is wrapped in the field provider');
  t.ok(!nodes('').some(x => x.type === 'FieldProvider'),
       'and the Graphics dropdowns are left outside it');
  // A row that only exists while its parent is on is a sub-setting, and the field
  // indents it the way Steam's own nested settings are shown.
  t.ok(frows('NOTPROTON_BETA=1 %command%')
         .find(x => x.props.label.startsWith('Beta:')).props.indentLevel === 1,
       'a dependent row is indented under its parent');
  t.ok(frows('NOTPROTON_BETA=1 %command%')
         .find(x => x.props.label === 'Beta').props.indentLevel === undefined,
       'and a top-level row is not');
  t.ok(frows('').find(x => x.props.label === 'Beta').props.description === 'Why Beta.',
       "a plugin's description reaches the row");
  t.ok(frows('').find(x => x.props.label.startsWith('Alpha')).props.description === undefined,
       'a plugin without one passes no description at all');

  const CHAIN = JSON.stringify([
    { k: 'NOTPROTON_BETA', l: 'Beta', on: '1', off: '0', dep: '', d: '' },
    { k: 'NOTPROTON_BETA_SUB', l: 'Beta: extra', on: '1', off: '0',
      dep: 'NOTPROTON_BETA', d: '' },
    { k: 'NOTPROTON_BETA_SUB_SUB', l: 'Beta: more', on: '1', off: '0',
      dep: 'NOTPROTON_BETA_SUB', d: '' },
  ]).replace(/"(\w+)":/g, '$1:');
  const chain = ready => {
    const { render } = panel(emit, form, undefined, { ready, feats: CHAIN });
    return o => walk(render({ details: details(o) }))
      .filter(x => x.type === 'ToggleField').map(x => x.props.label);
  };
  t.ok(chain('{}')('NOTPROTON_BETA_SUB=1 NOTPROTON_BETA_SUB_SUB=1 %command%')
         .every(l => !l.startsWith('Beta:')),
       'a row stays hidden while any plugin above it is off');
  t.ok(chain('{}')('NOTPROTON_BETA=1 NOTPROTON_BETA_SUB=1 %command%').includes('Beta: more'),
       'and appears once the whole chain is on');
  t.ok(!chain('{"NOTPROTON_BETA":0}')('NOTPROTON_BETA=1 %command%').includes('Beta: extra'),
       'a parent that is not installed does not count as on');
  const { render: PB } = panel(emit, form, undefined,
                              { ready: '{"NOTPROTON_RAW_CONTROLLERS":0}', feats: CHAIN });
  t.ok(walk(PB({ details: details('') })).filter(x => x.type === 'Toggle')
         .every(x => x.props.disabled !== true),
       'readiness never disables a built-in row');

  const rowless = nodes('').filter(x => x.type === 'div' && typeof x.props.ref === 'function');
  t.ok(rowless.length === 0, 'no prefix row before the page defines one');
  const rowsFor = [];
  global.MSCXPrefixRow = (e, id) => rowsFor.push(id);
  const prefix = nodes('').filter(x => x.type === 'div' && typeof x.props.ref === 'function');
  if (prefix.length === 1) prefix[0].props.ref({});
  delete global.MSCXPrefixRow;
  t.ok(prefix.length === 1 && rowsFor[0] === 287700, 'the panel hosts the prefix row for its game');

  // Runner variants are a single choice per dimension, so they render as a dropdown
  // rather than as toggles: nothing has to keep two rows from being on at once, and the
  // value written is the one compat_run.sh resolves.
  const VARS = JSON.stringify([
    { k: 'one', l: 'Build one', v: 'Backend', t: ['notproton'] },
    { k: 'two', l: 'Build two', v: 'Backend', t: ['notproton', 'notproton-26.3'] },
    { k: 'three', l: 'Build three', v: 'Loader', t: ['notproton'] },
    { k: 'elsewhere', l: 'For another runner', v: 'Backend', t: ['notproton-26.3'] },
  ]).replace(/"(\w+)":/g, '$1:');

  const { render: PV, written: vwritten } = panel(emit, form, undefined, { vars: VARS });
  const vnodes = opts => walk(PV({ details: details(opts) }));
  // The picker is the DropDownField itself: it lays out its own label, so there is no
  // wrapper row to look inside.
  const vpicks = opts => vnodes(opts).filter(
    x => x.type === 'Dropdown' && ['Backend', 'Loader'].includes(x.props.label));
  const vdrop = (opts, id) =>
    vpicks(opts).find(x => x.props.label === id);
  const vwrite = (opts, id, data) => {
    vwritten.length = 0;
    vdrop(opts, id).props.onChange({ data });
    return vwritten.length ? vwritten[0].opts : null;
  };

  t.ok(vpicks('').length === 2, 'one row per variant the tool has builds for');
  t.ok(vpicks('').map(x => x.props.label).join(',') === 'Backend,Loader',
       'each row is labelled for the variant it chooses');
  // Inside the provider the field lays itself out, so none of the hard spaces or row
  // CSS that stood in for that survives.
  t.ok(vpicks('').every(x => !/\u00a0/.test(x.props.label)),
       'with no hard spaces faking a gap');
  t.ok(vpicks('').every(x => x.props.layout === 'inline'),
       'the label sits beside the control rather than above it');
  t.ok(vpicks('').every(x => x.props.strClassName === undefined),
       'and no row class faking a flex row');
  t.ok(vnodes('').filter(x => x.type === 'Section')
         .some(x => x.props.label === 'Developer'),
       'variants alone are enough for a Developer section');
  t.ok(vdrop('', 'Backend').props.rgOptions.map(o => o.data).join(',') === ',one,two',
       'it offers the default and that variant’s builds, in descriptor order');
  t.ok(vdrop('', 'Backend').props.rgOptions[1].label === 'Build one',
       'a build is named by its label, not its key');
  t.ok(!vdrop('', 'Backend').props.rgOptions.some(o => o.data === 'elsewhere'),
       'a variant that does not fit this tool is not offered');
  t.ok(vdrop('', 'Backend').props.rgOptions[0].label === 'Default',
       'the empty choice is named for what it means: whatever the runner ships');
  t.ok(vdrop('', 'Loader').props.rgOptions.map(o => o.data).join(',') === ',three',
       'the other variant offers only its own');
  {
    const AVARS = JSON.stringify([
      { k: 'here', l: 'Here', v: 'Pack', t: ['notproton'], ap: ['287700'] },
      { k: 'there', l: 'There', v: 'Pack', t: ['notproton'], ap: ['631510'] },
      { k: 'any', l: 'Any', v: 'Pack', t: ['notproton'] },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PA } = panel(emit, form, undefined, { vars: AVARS });
    const apick = opts => walk(PA({ details: details(opts) })).find(
      x => x.type === 'Dropdown' && x.props.label === 'Pack');
    t.ok(apick('').props.rgOptions.map(o => o.data).join(',') === ',here,any',
         'a variant limited to other games is not offered for this one');
    t.ok(apick('NOTPROTON_RUNNER_VARIANT=there %command%').props.rgOptions.map(o => o.data).join(',')
         === ',here,there,any',
         'unless this game already uses it');
  }
  t.ok(vdrop('', 'Backend').props.selectedOption === '',
       'nothing selected shows as the default');
  t.ok(vdrop('NOTPROTON_RUNNER_VARIANT=two %command%', 'Backend')
         .props.selectedOption === 'two',
       'a launch option selects its variant');
  t.ok(vdrop('NOTPROTON_RUNNER_VARIANT=two %command%', 'Loader')
         .props.selectedOption === '',
       'and leaves another variant alone');

  t.ok(vwrite('', 'Backend', 'one') === 'NOTPROTON_RUNNER_VARIANT=one %command%',
       'picking one writes the launch option');
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=one %command%', 'Backend', '') === '',
       'picking the default clears it');
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=one %command%', 'Backend', 'two')
         === 'NOTPROTON_RUNNER_VARIANT=two %command%',
       'picking another build of the same variant replaces it');
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=one %command%', 'Loader', 'three')
         === 'NOTPROTON_RUNNER_VARIANT=one+three %command%',
       'a second variant joins rather than replaces');
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=one+three %command%', 'Backend', '')
         === 'NOTPROTON_RUNNER_VARIANT=three %command%',
       'clearing one variant keeps the other');
  // compat_run.sh sorts the names before naming the runner, so the panel sorts too and
  // one combination cannot end up with two runner directories.
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=three %command%', 'Backend', 'one')
         === 'NOTPROTON_RUNNER_VARIANT=one+three %command%',
       'the written order is sorted, whichever order it was picked in');
  // A build that exists but belongs to another runner is kept: switching the compat tool
  // back has to restore it.
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=elsewhere %command%', 'Loader', 'three')
         === 'NOTPROTON_RUNNER_VARIANT=elsewhere+three %command%',
       'a build for another runner is left in place');
  // One no descriptor exists for is not: it can never be chosen or restored here, and
  // leaving it in made every later choice resolve to nothing at all.
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=missing %command%', 'Backend', 'one')
         === 'NOTPROTON_RUNNER_VARIANT=one %command%',
       'a name with no descriptor is dropped');
  t.ok(vwrite('NOTPROTON_RUNNER_VARIANT=elsewhere %command%', 'Backend', 'one')
         === 'NOTPROTON_RUNNER_VARIANT=one %command%',
       'and so is another runner\u2019s build of the variant being set');

  {
    // A variant of a graphics backend's folder is a choice of backend, so it sits in the
    // Graphics dropdown under the backend it replaces.
    const GVARS = JSON.stringify([
      { k: 'async', l: 'DXVK async', v: 'DXVK', b: 'dxvk', t: ['notproton'] },
      { k: 'dxmt-mod', l: 'DXMT patched', v: 'DXMT', b: 'dxmt', t: ['notproton'] },
      { k: 'three', l: 'Build three', v: 'Loader', t: ['notproton'] },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PG, written: gwritten } = panel(emit, form, undefined, { vars: GVARS });
    const gnodes = opts => walk(PG({ details: details(opts) }));
    const gdrop = opts => gnodes(opts).find(x => x.type === 'Dropdown');
    const gwrite = (opts, data) => {
      gwritten.length = 0;
      gdrop(opts).props.onChange({ data });
      return gwritten.length ? gwritten[0].opts : null;
    };
    t.ok(gdrop('').props.rgOptions.map(o => o.data).join(',')
           === ',d3dmetal,dxmt,var:dxmt-mod,dxvk,var:async,wined3d',
         'each graphics variant follows its backend');
    t.ok(gdrop('').props.rgOptions.find(o => o.data === 'var:async').label === 'DXVK async',
         'named by its label');
    t.ok(!gnodes('').some(x => x.type === 'Dropdown' && ['DXVK', 'DXMT'].includes(x.props.label)),
         'and not offered again under Developer');
    t.ok(gnodes('').some(x => x.type === 'Dropdown' && x.props.label === 'Loader'),
         'a variant of anything else stays under Developer');
    t.ok(gwrite('', 'var:async')
           === 'CX_GRAPHICS_BACKEND=dxvk NOTPROTON_RUNNER_VARIANT=async %command%',
         'picking one sets its backend and the variant');
    t.ok(gdrop('CX_GRAPHICS_BACKEND=dxvk NOTPROTON_RUNNER_VARIANT=async %command%')
           .props.selectedOption === 'var:async',
         'and shows as picked');
    t.ok(gdrop('CX_GRAPHICS_BACKEND=dxmt NOTPROTON_RUNNER_VARIANT=async %command%')
           .props.selectedOption === 'dxmt',
         'a variant of another backend does not');
    t.ok(gwrite('CX_GRAPHICS_BACKEND=dxvk NOTPROTON_RUNNER_VARIANT=async+three %command%', 'dxvk')
           === 'CX_GRAPHICS_BACKEND=dxvk NOTPROTON_RUNNER_VARIANT=three %command%',
         'the plain backend drops the variant and keeps the others');
    t.ok(gwrite('CX_GRAPHICS_BACKEND=dxvk NOTPROTON_RUNNER_VARIANT=async %command%', 'var:dxmt-mod')
           === 'CX_GRAPHICS_BACKEND=dxmt NOTPROTON_RUNNER_VARIANT=dxmt-mod %command%',
         'another backend’s variant replaces it');
    t.ok(gwrite('NOTPROTON_RUNNER_VARIANT=three %command%', 'dxmt')
           === 'CX_GRAPHICS_BACKEND=dxmt NOTPROTON_RUNNER_VARIANT=three %command%',
         'a backend with no variant leaves the others alone');
  }

  const VFEATS = JSON.stringify([
    { k: 'NOTPROTON_HEADSET', l: 'Headset', on: '1', off: '', dep: '', d: '', va: ['one'], rn: 1 },
    { k: 'NOTPROTON_ELSEWHERE', l: 'Elsewhere', on: '1', off: '', dep: '', d: '', va: ['elsewhere'], rn: 1 },
    { k: 'NOTPROTON_GONE', l: 'Gone', on: '1', off: '', dep: '', d: '', va: ['missing'], rn: 1 },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render: PVF } = panel(emit, form, undefined, { vars: VARS, feats: VFEATS, ready: '{}' });
  const vfrow = (opts, l) => walk(PVF({ details: details(opts) }))
    .find(x => x.type === 'ToggleField' && x.props.label.startsWith(l));
  const vfnote = opts => JSON.stringify(vfrow(opts, 'Headset').props.description || '');

  t.ok(vfrow('', 'Headset').props.disabled === false, 'variant on this tool');
  t.ok(vfrow('', 'Elsewhere').props.disabled === false
         && vfrow('', 'Elsewhere').props.label === 'Elsewhere',
       'variant on another tool');
  t.ok(vfrow('', 'Gone').props.disabled === true, 'missing variant');
  t.ok(vfnote('NOTPROTON_HEADSET=1 NOTPROTON_RUNNER_VARIANT=two %command%')
         .includes('Not used while Backend is set to Build two'),
       'clash note');
  t.ok(!vfnote('NOTPROTON_HEADSET=1 NOTPROTON_RUNNER_VARIANT=one %command%').includes('Not used'),
       'own variant, no note');
  t.ok(!vfnote('NOTPROTON_HEADSET=1 NOTPROTON_RUNNER_VARIANT=three %command%').includes('Not used'),
       'other group, no note');
  t.ok(!vfnote('NOTPROTON_RUNNER_VARIANT=two %command%').includes('Not used'), 'plugin off, no note');
  const vfdrop = (opts, id) => walk(PVF({ details: details(opts) }))
    .find(x => x.type === 'Dropdown' && x.props.label === id);
  t.ok(vfdrop('', 'Backend').props.rgOptions.map(o => o.data).join(',') === ',two',
       'claimed variant not offered');
  t.ok(vfdrop('NOTPROTON_RUNNER_VARIANT=one %command%', 'Backend').props.rgOptions
         .map(o => o.data).join(',') === ',one,two',
       'unless already picked');
  {
    const CFEATS = JSON.stringify([
      { k: 'NOTPROTON_LOADER', l: 'Loader', on: '1', off: '', dep: '', d: '', va: ['three'], rn: 1 },
    ]).replace(/"(\w+)":/g, '$1:');
    const { render: PC } = panel(emit, form, undefined, { vars: VARS, feats: CFEATS, ready: '{}' });
    t.ok(!walk(PC({ details: details('') })).some(x => x.type === 'Dropdown' && x.props.label === 'Loader'),
         'fully claimed group has no dropdown');
  }

  t.ok(/\.DesktopUI \.MSCXPanel button\[role=combobox\]\.DialogButton\{[^}]*font-size:13px/.test(css[0].props.children),
       'a variant dropdown is sized like the other controls');
  t.ok(!css[0].props.children.includes('MSCXRowPick'),
       'no hand-rolled picker row styling survives');
  // layout:"inline" does not reach this field in the compat page -- without MSCXRow's
  // display:flex the label stacks above the control -- so the flex row has to stay.
  t.ok(/\.MSCXRow\{[^}]*display:flex/.test(css[0].props.children),
       'the row keeps the flex that actually puts label and control on one line');
  t.ok(!sections(nodes('')).includes('Developer'),
       'no variants and no descriptors still means no Developer section');

  const { render: S } = panel(emit, form, undefined, { names: ['o', 't'] });
  const shadowed = walk(S({ details: details('CX_GRAPHICS_BACKEND=dxmt %command%') }));
  t.ok(JSON.stringify(shadowed) === JSON.stringify(nodes('CX_GRAPHICS_BACKEND=dxmt')),
       'a page naming its runtime and barrel o and t renders the same panel');

  failed += t.failed;
}
console.log(failed ? `\n${failed} failure(s)` : '\nboth shapes pass');
process.exit(failed ? 1 : 0);
