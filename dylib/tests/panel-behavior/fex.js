// On the FEX build the panel drops the controls that cannot take effect there, and
// the Rosetta build keeps every one of them.
'use strict';
const fs = require('fs');
const path = require('path');
const { panel, walk, details, runner, liveList, FORMS } = require('./harness');

const emit = process.argv[2];
if (!emit) { console.error('usage: fex.js <emit>'); process.exit(2); }

const AVX = 'Advertise AVX2 to Rosetta';
const X87 = 'Reduced x87 Precision (Reducing precision improves game performance, is enabled by default in CrossOver Preview)';

// The hook passes only FEX tools; notproton-rosetta stands for a Rosetta tool next to it.
const FEX_TOOLS = ['notproton-fex'];

let failed = 0;
for (const form of Object.keys(FORMS)) {
  for (const fex of [false, true]) {
    const { render: P, written } = panel(emit, form, undefined, { fexTools: FEX_TOOLS });
    const t = runner(`${form}, ${fex ? 'FEX' : 'Rosetta'}`);
    const tool = fex ? 'notproton-fex' : 'notproton-rosetta';
    const nodes = opts =>
      walk(P({ details: details(opts + ' %command%', { strCompatToolName: tool }) }));
    const toggles = ns => ns.filter(x => x.type === 'Toggle').map(x => x.props.label);
    const backends = ns => ns.find(x => x.type === 'Dropdown').props.rgOptions.map(o => o.data);

    let r = nodes('');
    t.ok(backends(r).includes('d3dmetal') === !fex,
         `D3DMetal is ${fex ? 'not ' : ''}offered (${backends(r)})`);
    t.ok(toggles(r).includes(AVX) === !fex, `the AVX2 row is ${fex ? 'hidden' : 'shown'}`);
    t.ok(toggles(r).includes(X87) === fex, `the x87 row is ${fex ? 'shown' : 'hidden'}`);
    t.ok(r.some(x => x.type === 'Section' && x.props.label === 'CPU Emulation') === fex,
         `the FEX section is ${fex ? 'shown' : 'hidden'}`);
    if (!fex) {
      const avx = ns => ns.find(x => x.type === 'Toggle' && x.props.label === AVX);
      t.ok(avx(r).props.checked === true, 'the AVX2 row is on by default');
      written.length = 0;
      avx(r).props.onChange(false);
      t.ok(written[written.length - 1].opts.includes('ROSETTA_ADVERTISE_AVX=0'),
           `turning the AVX2 row off writes 0 (${written[written.length - 1].opts})`);
      const off = nodes('ROSETTA_ADVERTISE_AVX=0');
      t.ok(avx(off).props.checked === false, 'a game set to 0 shows the AVX2 row off');
      written.length = 0;
      avx(off).props.onChange(true);
      t.ok(!written[written.length - 1].opts.includes('ROSETTA_ADVERTISE_AVX'),
           `turning the AVX2 row on removes the entry (${written[written.length - 1].opts})`);
      t.ok(avx(nodes('ROSETTA_ADVERTISE_AVX=1')).props.checked === true, 'a game set to 1 shows the AVX2 row on');
    }
    if (fex) {
      const x87 = ns => ns.find(x => x.type === 'Toggle' && x.props.label === X87);
      t.ok(x87(r).props.checked === true, 'the x87 row is on by default');
      written.length = 0;
      x87(r).props.onChange(false);
      t.ok(written[written.length - 1].opts.includes('FEX_X87REDUCEDPRECISION=0'),
           `turning the x87 row off writes 0 (${written[written.length - 1].opts})`);
      const off = nodes('FEX_X87REDUCEDPRECISION=0');
      t.ok(x87(off).props.checked === false, 'a game set to 0 shows the x87 row off');
      written.length = 0;
      x87(off).props.onChange(true);
      t.ok(!written[written.length - 1].opts.includes('FEX_X87REDUCEDPRECISION'),
           `turning the x87 row on removes the entry (${written[written.length - 1].opts})`);
    }
    t.ok(toggles(r).includes('DLSS') === !fex,
         `automatic ${fex ? 'hides' : 'shows'} the D3DMetal DLSS row`);
    t.ok(r.filter(x => x.props.label === 'DLSS').length === (fex ? 0 : 1),
         'Automatic shows only an available DLSS control');

    r = nodes('CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1');
    const picked = r.find(x => x.type === 'Dropdown').props.selectedOption;
    t.ok(backends(r).includes('d3dmetal') === !fex && picked === (fex ? '' : 'd3dmetal'),
         `a game set to D3DMetal shows ${fex ? 'Automatic' : 'D3DMetal'} (${picked})`);
    t.ok(toggles(r).includes('DLSS') === !fex,
         `D3DMetal ${fex ? 'hides' : 'shows'} its DLSS row`);

    r = nodes('CX_GRAPHICS_BACKEND=dxmt');
    const dlss = r.find(x => x.type === 'ToggleField' && x.props.label === 'DLSS');
    t.ok(dlss?.props.description === "For supported games, also enable DLSS in the game's graphics settings." &&
         r.some(x => x.type === 'Section' && x.props.label.startsWith('MetalFX')),
         'DXMT shows its DLSS toggle with in-game instructions and keeps MetalFX');
    written.length = 0;
    dlss?.props.onChange(true);
    t.ok(written[0]?.opts === 'DXMT_ENABLE_NVEXT=1 CX_GRAPHICS_BACKEND=dxmt %command%',
         'the DXMT toggle enables DLSS on the selected runner');
    for (const l of ['Metal HUD', 'MSync', 'High Resolution'])
      t.ok(toggles(r).includes(l), `${l} stays`);

    written.length = 0;
    nodes('CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1').find(x => x.type === 'Dropdown')
      .props.onChange({ data: 'dxmt' });
    const opts = written[written.length - 1].opts;
    t.ok(opts.includes('CX_GRAPHICS_BACKEND=dxmt') && !opts.includes('D3DM_ENABLE_METALFX'),
         `switching off D3DMetal drops its flag (${opts})`);

    // Only picking a FEX tool clears hidden values.
    written.length = 0;
    const kept = 'ROSETTA_ADVERTISE_AVX=1 CX_GRAPHICS_BACKEND=dxvk';
    r = nodes(kept);
    r.find(x => x.type === 'Toggle' && x.props.label === 'Metal HUD').props.onChange(true);
    t.ok(written[written.length - 1].opts.includes('ROSETTA_ADVERTISE_AVX=1'),
         'editing another row keeps the AVX2 value');
    failed += t.failed;
  }

  // A game with no tool name runs under the fallback tool.
  for (const first of [false, true]) {
    const fallback = first ? 'notproton-fex' : 'notproton-rosetta';
    const { render: P } = panel(emit, form, undefined, { fallback, fexTools: FEX_TOOLS });
    const t = runner(`${form}, unmapped, fallback ${fallback}`);
    const r = walk(P({ details: details('', { strCompatToolName: '' }) }));
    const offered = r.find(x => x.type === 'Dropdown').props.rgOptions.map(o => o.data);
    t.ok(offered.includes('d3dmetal') === !first,
         `D3DMetal is ${first ? 'not ' : ''}offered (${offered})`);
    failed += t.failed;
  }

  const { render: L } = panel(emit, form, undefined, { fexTools: ['notproton-fex-41069'] });
  const tp = runner(`${form}, FEX tool name prefix`);
  const pr = walk(L({ details: details('', { strCompatToolName: 'notproton-fex' }) }));
  tp.ok(pr.find(x => x.type === 'Dropdown').props.rgOptions.some(o => o.data === 'd3dmetal'),
        'a tool whose name prefixes a FEX tool keeps the Rosetta options');
  failed += tp.failed;
}

for (const form of Object.keys(FORMS)) {
  const { pick, written } = panel(emit, form, undefined, { fexTools: FEX_TOOLS });
  const t = runner(`${form}, picking a tool`);
  const choose = (opts, tool) => {
    written.length = 0;
    pick(details(opts), tool);
    return written.length ? written[written.length - 1].opts : null;
  };
  const all = 'WINEDEBUG=-all CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1 MTL_HUD_ENABLED=1 ' +
              "ROSETTA_ADVERTISE_AVX=0 FEX_X87REDUCEDPRECISION=0 DXMT_CONFIG='a;b' %command% -novid";
  const r = choose(all, 'notproton-fex');
  t.ok(r === "WINEDEBUG=-all MTL_HUD_ENABLED=1 FEX_X87REDUCEDPRECISION=0 DXMT_CONFIG='a;b' %command% -novid",
       `picking FEX drops only the D3DMetal and Rosetta entries (${r})`);
  t.ok(choose(all, 'notproton-rosetta') === null, 'picking a Rosetta tool writes nothing');
  t.ok(choose('D3DM_lower=1 %command%', 'notproton-fex') === null,
       'names the launch script does not forward are left alone');
  for (const o of ['>D3DM_LOG=1 %command%', "X=$'a\\'b D3DM_Y=1 c' %command%",
                   'wrapper <(x) D3DM_Y=1 %command%', 'D3DM_Y=1 \\\n%command%'])
    t.ok(choose(o, 'notproton-fex') === null, `text the parser does not model is left alone (${o})`);
  t.ok(choose('CX_GRAPHICS_BACKEND=dxmt %command%', 'notproton-fex') === null,
       'another backend is not a reason to write');
  t.ok(choose('-novid CX_GRAPHICS_BACKEND=d3dmetal', 'notproton-fex') === null,
       'text after the game, not set before %command%, is left alone');
  failed += t.failed;
}

for (const form of Object.keys(FORMS)) {
  const globals = { document: { documentElement: { lang: 'en' } },
                    MSCXLive: { s: 0, r: {}, f: [], v: [], m: ['fexmac'] } };
  const { pick, written } = panel(emit, form, globals, { fexTools: FEX_TOOLS });
  const t = runner(`${form}, picking a macOS tool`);
  const choose = (opts, tool = 'fexmac') => {
    written.length = 0;
    pick(details(opts), tool);
    return written.length ? written[written.length - 1].opts : null;
  };
  const keys = [...fs.readFileSync(path.join(__dirname, '../../feats/defaults.c'), 'utf8')
    .matchAll(/^\s*\{ "([A-Z0-9_]+)",\s+(?:ROSETTA|FEX)/gm)].map(m => m[1]);
  t.ok(keys.length > 10, `the default settings are found (${keys.length})`);
  for (const k of keys)
    t.ok(choose(`${k}=1 %command%`) === '', `${k} is removed`);
  t.ok(choose('WINEMSYNC=1 ROSETTA_ADVERTISE_AVX=1 D3DM_ENABLE_METALFX=1 MTL_HUD_ENABLED=1 %command%') === '',
       'Half-Life 2\'s options are cleared');
  t.ok(choose('NOTPROTON_FEX_OVERLAY=1 NOTPROTON_ENV_FOO=1 NOTPROTON_HUD=1 %command%') === '',
       'NotProton\'s own variables and plugin rows are removed');
  t.ok(choose('WINEMSYNC=1 %command% -novid +map x') === '%command% -novid +map x',
       'the game\'s arguments stay');
  t.ok(choose('WINEMSYNC=1 MY_VAR=1 %command%') === 'MY_VAR=1 %command%', 'other variables stay');
  t.ok(choose("/usr/bin/env NOTPROTON_PLUGIN_LIBS='/a b.dylib' WINEMSYNC=1 %command%")
       === "/usr/bin/env NOTPROTON_PLUGIN_LIBS='/a b.dylib' %command%",
       'the plugin list for the macOS tool stays');
  t.ok(choose('/usr/bin/env WINEMSYNC=1 %command%') === '', 'an env call left with nothing goes too');
  t.ok(choose('MY_VAR=1 %command%') === null, 'nothing to remove writes nothing');
  t.ok(choose('WINEMSYNC=1 %command%', 'fexmac-elf') === null, 'a tool not in the list is left alone');
  t.ok(choose('-novid WINEMSYNC=1') === null, 'text after the game is left alone');
  failed += t.failed;
}

for (const form of Object.keys(FORMS)) {
  const f = [
    { k: 'NOTPROTON_HUD', l: 'Hud', on: '1', cw: ['*'], rq: '/lib/libhud.dylib', ar: 3,
      ev: ['HUD=1', 'HUD_PATH=/a'] },
    { k: 'NOTPROTON_ENV_HUD_POS', l: 'Pos', on: '1', cw: ['*'], ty: 'choice' },
    { k: 'NOTPROTON_CXONLY', l: 'Cx', on: '1', rq: '/lib/cx.dylib', ar: 3, ev: ['CX=1'] },
    { k: 'NOTPROTON_BAD', l: 'Bad', on: '1', cw: ['*'], rq: '/lib/bad.dylib', ar: 0 },
    { k: 'NOTPROTON_STAGED', l: 'Staged', on: '1', cw: ['*'], ev: ['ST=1'], rn: 1 },
    { k: 'NOTPROTON_VR', l: 'Vr', on: '1', cw: ['*'], ev: ['VR_CONFIG_PATH=C:\\vr'] },
  ];
  const globals = { document: { documentElement: { lang: 'en' } },
                    MSCXLive: { s: 0, r: {}, f, v: [], m: ['fexmac'] } };
  const { pick, written } = panel(emit, form, globals, { fexTools: FEX_TOOLS });
  const t = runner(`${form}, carrying plugins to a macOS tool`);
  const choose = (opts, tool = 'fexmac') => {
    written.length = 0;
    pick(details(opts), tool);
    return written.length ? written[written.length - 1].opts : null;
  };
  t.ok(choose('NOTPROTON_HUD=1 NOTPROTON_ENV_HUD_POS=tl %command%')
       === '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 HUD_PATH=/a HUD_POS=tl %command%',
       'a plugin saved for CrossOver is carried over in the shared form');
  t.ok(choose('NOTPROTON_CXONLY=1 %command%') === '', 'one that is not for the tool is dropped');
  f[0].pd = 2;
  f[0].de = 2;
  t.ok(choose('NOTPROTON_HUD=0 WINEMSYNC=1 %command%') === 'NOTPROTON_HUD=0 %command%',
       'a row on by default that the game turned off stays off');
  t.ok(choose('NOTPROTON_ENV_HUD_POS=0 %command%') === '/usr/bin/env HUD_POS=0 %command%',
       'which a row holding a value doesn\'t count as');
  delete f[0].pd;
  delete f[0].de;
  t.ok(choose('NOTPROTON_BAD=1 %command%') === '', 'and so is one whose dylib is not a Mach-O');
  t.ok(choose('NOTPROTON_STAGED=1 %command%') === '', 'and one only our runner can deliver');
  t.ok(choose('/usr/bin/env HUD_PATH=/b NOTPROTON_HUD=1 %command%')
       === '/usr/bin/env NOTPROTON_PLUGIN_LIBS=/lib/libhud.dylib HUD=1 HUD_PATH=/b:/a %command%',
       'a *_PATH variable gets the plugin\'s entry added to it');
  t.ok(choose("/usr/bin/env VR_CONFIG_PATH='C:\\vr' NOTPROTON_VR=1 %command%")
       === "/usr/bin/env VR_CONFIG_PATH='C:\\vr' %command%",
       'a drive path already there is not added a second time');
  t.ok(choose('NOTPROTON_HUD=0 %command%') === '', 'a plugin switched off is not carried');
  t.ok(choose('HUD_POS=br NOTPROTON_ENV_HUD_POS=tl %command%') === 'HUD_POS=br %command%',
       'a value already saved under its own name wins');
  failed += t.failed;
}

for (const form of Object.keys(FORMS)) {
  const P = JSON.stringify([
    { k: 'NOTPROTON_VR', l: 'Vr', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ev: ['VR_CONFIG_PATH=C:\\ProgramData\\xrizer'] },
    { k: 'NOTPROTON_VR2', l: 'Vr2', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ev: ['VR_CONFIG_PATH=C:\\a;D:\\b'] },
    { k: 'NOTPROTON_LAYER', l: 'Layer', on: '1', off: '', dep: '', d: '', cw: ['*'],
      ev: ['VK_LAYER_PATH=/new'] },
  ]).replace(/"(\w+)":/g, '$1:');
  const { render, written } = panel(emit, form, liveList(P, ['fexmac']), { feats: P });
  const t = runner(`${form}, Windows paths in *_PATH`);
  const row = (l, o) => walk(render({ details: details(o, { strCompatToolName: 'fexmac' }) }))
    .find(x => x.props && x.props.label === l);
  const flip = (l, o, v) => { written.length = 0; row(l, o).props.onChange(v); return written.at(-1).opts; };
  const on = "/usr/bin/env VR_CONFIG_PATH='C:\\ProgramData\\xrizer' %command%";
  t.ok(flip('Vr', '', true) === on, 'turning it on writes the drive path whole');
  t.ok(row('Vr', on).props.checked === true, 'and it reads back as on');
  t.ok(flip('Vr', on, true) === on, 'turning it on again adds no second copy');
  t.ok(flip('Vr', on, false) === '', 'turning it off leaves nothing behind');
  t.ok(flip('Vr', "/usr/bin/env VR_CONFIG_PATH='C:\\ProgramData\\xrizer:C:\\ProgramData\\xrizer' %command%", true)
       === on, 'a value doubled by the old split is cleaned up');
  const list = "/usr/bin/env VR_CONFIG_PATH='C:\\a;D:\\b' %command%";
  t.ok(row('Vr2', list).props.checked === true, 'a ; list with drive letters reads as on');
  t.ok(flip('Vr2', list, false) === '', 'and turning it off leaves nothing behind');
  t.ok(flip('Layer', '/usr/bin/env VK_LAYER_PATH=/old %command%', true)
       === '/usr/bin/env VK_LAYER_PATH=/old:/new %command%', 'a Unix list still splits at its colons');
  failed += t.failed;
}

{
  const t = runner('reserved names');
  const run = fs.readFileSync(path.join(__dirname, '../../feats/compat_run.sh'), 'utf8');
  const web = fs.readFileSync(path.join(__dirname, '../../feats/webpatch.c'), 'utf8');
  const sh = /np_env_reserved\(\) \{\n  case "\$1" in\n([\s\S]*?\)\n)/.exec(run);
  const js = /#define NP_RESERVED_ENV ((?:"[^"\n]*"[ \\\n]*)+)/.exec(web);
  const norm = l => [...new Set(l.split('|').map(x => x.replace(/\\\\w\*|\*/, '*').trim()))].sort().join(' ');
  t.ok(sh && js, 'both lists are found');
  if (sh && js)
    t.ok(norm(sh[1].replace(/[()\\\n]/g, ' ').replace(/\s+/g, ' ').replace(/ \| /g, '|').replace(/\|\s*$/, ''))
         === norm(js[1].replace(/["\\\s]/g, '')),
         'the panel refuses the same names the run script does');
  failed += t.failed;
}

{
  const opts = 'CX_GRAPHICS_BACKEND=d3dmetal MTL_HUD_ENABLED=1 %command%';
  const globals = { document: { documentElement: { lang: 'en' } },
                    appDetailsStore: { GetAppDetails: id => id === 287700 ? details(opts) : undefined } };
  const { toolQuery, written } = panel(emit, 'statement', globals,
                                       { fallback: 'notproton-fex', fexTools: FEX_TOOLS });
  const t = runner('statement, the new tool picker');
  const data = { default_tool_identifier: 'notproton-fex',
                 aliases: [{ alias: 'np-latest', current_tool_name: 'notproton-fex' },
                           { alias: 'np-rosetta', current_tool_name: 'notproton-rosetta' }] };
  const choose = (value, id = 287700, d = data) => {
    const saved = [];
    written.length = 0;
    const [query, set] = toolQuery([{ data: d }, v => saved.push(v)], id);
    set(value);
    return { query, saved, opts: written.length ? written[written.length - 1].opts : null };
  };
  let r = choose('notproton-fex');
  t.ok(r.saved[0] === 'notproton-fex' && r.query.data === data, 'the query and the pick still reach Steam');
  t.ok(r.opts === 'MTL_HUD_ENABLED=1 %command%', `picking FEX drops the D3DMetal entry (${r.opts})`);
  t.ok(choose('').opts === 'MTL_HUD_ENABLED=1 %command%', 'the default entry counts as the default tool');
  t.ok(choose('', 287700, { ...data, default_tool_identifier: '' }).opts === 'MTL_HUD_ENABLED=1 %command%',
       'with no default saved, the default entry counts as the fallback tool');
  t.ok(choose('', 287700, { ...data, default_tool_identifier: 'notproton-rosetta' }).opts === null,
       'a Rosetta default wins over a FEX fallback');
  t.ok(choose('np-latest').opts === 'MTL_HUD_ENABLED=1 %command%', 'an alias counts as its current tool');
  t.ok(choose('np-rosetta').opts === null, 'an alias for a Rosetta tool writes nothing');
  t.ok(choose('notproton-rosetta').opts === null, 'picking a Rosetta tool writes nothing');
  r = choose('notproton-fex', null);
  t.ok(r.saved[0] === 'notproton-fex' && r.opts === null, 'the settings page picker has no game to edit');
  t.ok(choose('notproton-fex', 4000).opts === null, 'a game with no loaded details is left alone');
  t.ok(choose('notproton-fex', 287700, null).opts === null, 'a picker with no tool list writes nothing');
  failed += t.failed;
}
for (const form of Object.keys(FORMS)) {
  const tool = 'notproton-fex-41428';
  const globals = { document: { documentElement: { lang: 'en' } },
                    MSCXBuilds: [{ id: tool, build: '27.0.0.41428-fex', runner: 'fex', label: 'X',
                                   override: null, dm: 1 }] };
  const { render: P, pick, written } = panel(emit, form, globals, { fexTools: [...FEX_TOOLS, tool] });
  const t = runner(`${form}, FEX with D3DMetal`);
  const nodes = opts => walk(P({ details: details(opts + ' %command%', { strCompatToolName: tool }) }));
  const toggles = ns => ns.filter(x => x.type === 'Toggle').map(x => x.props.label);
  const dd = ns => ns.find(x => x.type === 'Dropdown').props;
  let r = nodes('');
  t.ok(dd(r).rgOptions.some(o => o.data === 'd3dmetal'), 'D3DMetal is offered');
  t.ok(toggles(r).includes('DLSS'), 'automatic shows the D3DMetal DLSS row');
  t.ok(!toggles(r).includes(AVX) && toggles(r).includes(X87), 'the AVX2 row stays hidden, x87 stays');
  r = nodes('CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1');
  t.ok(dd(r).selectedOption === 'd3dmetal', `a game set to D3DMetal shows it (${dd(r).selectedOption})`);
  written.length = 0;
  pick(details('CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1 ROSETTA_ADVERTISE_AVX=0 %command%'), tool);
  const opts = written.length ? written[written.length - 1].opts : null;
  t.ok(opts === 'CX_GRAPHICS_BACKEND=d3dmetal D3DM_ENABLE_METALFX=1 %command%',
       `picking it keeps D3DMetal and drops only the Rosetta entry (${opts})`);
  failed += t.failed;
}

for (const form of Object.keys(FORMS)) {
  const tool = 'notproton-fex-41428', old = 'notproton-fex-41303';
  const globals = { document: { documentElement: { lang: 'en' } },
                    MSCXBuilds: [{ id: tool, build: '27.0.0.41428-fex', runner: 'fex', label: 'X', override: null, dm: 1, xa: 1 },
                                 { id: old, build: '27.0.0.41303-fex', runner: 'fex', label: 'Y', override: null }] };
  const { render: P, written } = panel(emit, form, globals, { fexTools: [...FEX_TOOLS, tool, old] });
  const t = runner(`${form}, the Emulation row`);
  const nodes = (opts, tn = tool) => walk(P({ details: details(opts + ' %command%', { strCompatToolName: tn }) }));
  const emu = ns => ns.find(x => x.type === 'FieldDropdown' && x.props.label === 'Emulation');
  let r = nodes('');
  t.ok(!!emu(r), 'a runner with CrossArch shows it');
  t.ok(emu(r) && emu(r).props.rgOptions.map(o => o.label).join(',') === 'Automatic,FEX,CrossArch',
       'with Automatic, FEX and CrossArch');
  t.ok(emu(r) && emu(r).props.selectedOption === '', 'Automatic when nothing is set');
  t.ok(!emu(nodes('', old)), 'a runner without CrossArch does not');
  r = nodes('CX_X86_EMULATOR=crossarch');
  t.ok(emu(r).props.selectedOption === 'crossarch', 'a game set to CrossArch shows it');
  written.length = 0;
  emu(nodes('')).props.onChange({ data: 'crossarch' });
  const last = () => written.length ? written[written.length - 1].opts : null;
  t.ok(/CX_X86_EMULATOR=crossarch/.test(last() || ''), `picking CrossArch writes it (${last()})`);
  written.length = 0;
  emu(r).props.onChange({ data: '' });
  t.ok(!/CX_X86_EMULATOR/.test(last() || ''), `picking Automatic clears it (${last()})`);
  failed += t.failed;
}

console.log(failed ? `\n${failed} failure(s)` : '\nFEX hides what it cannot run, Rosetta keeps everything');
process.exit(failed ? 1 : 0);
