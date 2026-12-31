// Runs the injected panel as a component, with the barrel and react stubbed, so the
// checks exercise the payload the gates actually write rather than a copy of it.
//
// Capture bytes stand in for names the page assigns, and expanding them to names no
// Steam build would pick keeps a check from passing only for the letters one build
// happened to use.
'use strict';
const fs = require('fs');
const { execFileSync } = require('child_process');

const expand = (s, caps) => s.replace(/[\u0001-\u0008\u0013-\u0016]/g, c => {
  if (!(c in caps)) throw new Error('payload uses unbound capture ' + c.charCodeAt(0));
  return caps[c];
});

const mk = (type, props) => ({ type, props });
const react = { jsx: mk, jsxs: mk, Fragment: 'Fragment' };
const STUB_TYPES = { XY: 'Section', m: 'Dropdown', Yh: 'Toggle', $n: 'Button', Vb: 'FieldDropdown', D0: 'Field',
                     y4: 'ToggleField', J1: 'FieldProvider', d3: 'Slider', gz: 'SnapSlider' };
const barrelFor = emit => Object.fromEntries(
  execFileSync(emit, ['barrel-names'], { encoding: 'utf8' }).trim().split('\n').map(n => {
    if (!(n in STUB_TYPES)) throw new Error('the page takes ' + n + ' from Steam and the harness has no stub');
    return [n, STUB_TYPES[n]];
  }));

// The two shapes take the payload in different forms and bind different names, which
// is the whole of the difference between them.
const FORMS = {
  component: { react: '\u0004', barrel: '\u0005' },
  statement: { react: '\u0003', barrel: '\u0004' },
  'statement-ui': { react: '\u0003', ui: true },
};

// `fallback` and `fexTools` stand in for what the hook sets before the transform.
function panel(emit, form, globals = { document: { documentElement: { lang: 'en' } } },
               { fallback = 'notproton', fexTools = [], names = ['R0', 'B0'], data = false, drop = [],
                 ready, feats, vars, showAll,
                 // What an install would carry. The panel renders for these and no others.
                 tools = ['notproton', 'notproton-26.3', 'notproton-fex', 'notproton-fex-rosetta',
                          'notproton-rosetta'],
                 flavors,
               } = {}) {
  // Feature rows are handed over rather than read from disk, so a check reads the same
  // on any machine and says nothing about which features an install carries.
  const env = { ...process.env };
  if (ready !== undefined) env.NP_TEST_READY = ready;
  if (feats !== undefined) env.NP_TEST_FEATS = feats;
  if (vars !== undefined) env.NP_TEST_VARS = vars;
  if (showAll) env.NP_TEST_SHOW_ALL = '1';
  // A build the page was given is a tool the install carries, as it is in a real one,
  // where the settings page lists a subset of what the compatibility folder holds.
  const all = [...new Set([...tools, ...(globals.MSCXBuilds || []).map(b => b && b.id),
                           ...fexTools])].filter(Boolean);
  env.NP_TEST_TOOLS = all.join(',');
  env.NP_TEST_FLAVORS = (flavors
    || all.map(n => n + '=' + (fexTools.includes(n) ? 'fex' : 'rosetta'))).join(',');
  const raw = execFileSync(emit, [form + (data ? '-data' : ''), fallback, ...fexTools],
                           { encoding: 'utf8', env }).trim();
  const barrel = barrelFor(emit);
  for (const n of drop) delete barrel[n];
  const f = FORMS[form];
  const body = expand(raw, f.ui ? { [f.react]: names[0] } : { [f.react]: names[0], [f.barrel]: names[1] });
  // component and statement test the panel without Steam's settings context.
  if (f.ui && !('MSCXUI' in globals))
    globals.MSCXUI = { ...barrel, Si: { Consumer: 'SettingsConsumer', Provider: 'SettingsProvider' }, ct: 'ButtonGroup' };
  const src = form === 'component' ? 'var ' + body.replace(/,$/, '') : body.replace(/;$/, '');
  const written = [];
  // A file dialog answers synchronously with the next entry in `files`, and rejects like Steam's when there is none.
  const dialogs = [], files = [], opened = [];
  const SteamClient = {
    Apps: { SetAppLaunchOptions: (appid, opts) => written.push({ appid, opts }) },
    System: { OpenFileDialog: q => {
      dialogs.push(q);
      const p = files.shift();
      return { then: (f, r) => p === undefined ? r && r({ result: 2 }) : f(p) };
    },
    OpenLocalDirectoryInSystemExplorer: p => opened.push('folder ' + p),
    OpenInSystemBrowser: u => opened.push('page ' + u) },
  };
  const build = new Function(names[0], names[1], 'SteamClient', 'globalThis',
    src + '\nreturn { MSCXOpts, MSCXPick: typeof MSCXPick === "function" ? MSCXPick : null,' +
    ' MSCXToolQuery: typeof MSCXToolQuery === "function" ? MSCXToolQuery : null,' +
    ' MSCXDefaultsPage: typeof MSCXDefaultsPage === "function" ? MSCXDefaultsPage : null };');
  const { MSCXOpts, MSCXPick, MSCXToolQuery, MSCXDefaultsPage } =
    build(react, barrel, SteamClient, globals);
  return { render: MSCXOpts, pick: MSCXPick, toolQuery: MSCXToolQuery,
           defaultsPage: MSCXDefaultsPage, written, globals, dialogs, files, opened };
}

// Function components are resolved rather than recorded, so a check sees the nodes the
// page ends up with and not the wrappers on the way there.
function walk(node, out = []) {
  if (!node || typeof node !== 'object') return out;
  if (Array.isArray(node)) { node.forEach(c => walk(c, out)); return out; }
  if (typeof node.type === 'function') return walk(node.type(node.props), out);
  if (node.type) out.push(node);
  // A context consumer's child is a function. 'Big' is the old button style.
  if (node.props && typeof node.props.children === 'function') walk(node.props.children({ strButtonClassName: 'Big' }), out);
  else if (node.props && node.props.children) walk(node.props.children, out);
  return out;
}

function liveList(feats, mac) {
  return { document: { documentElement: { lang: 'en' } },
           MSCXLive: { s: 0, r: {}, f: new Function('return ' + feats)(), v: [], m: mac } };
}

function details(launchOptions, over) {
  return Object.assign({
    unAppID: 287700,
    vecPlatforms: ['windows'],
    strCompatToolName: 'notproton',
    strLaunchOptions: launchOptions,
  }, over || {});
}

function runner(name) {
  let failed = 0;
  return {
    ok(cond, what) {
      if (!cond) failed++;
      console.log(`  ${cond ? 'PASS' : 'FAIL'}  [${name}] ${what}`);
    },
    get failed() { return failed; },
  };
}

function launchOptions(emit, globals = { document: { documentElement: { lang: 'en' } } }) {
  const raw = execFileSync(emit, ['launch-options'], { encoding: 'utf8' }).trim();
  const barrel = barrelFor(emit);
  const build = new Function('R0', 'B0', 'globalThis', 'return ' + raw + ';');
  return build(react, barrel, globals);
}

module.exports = { panel, launchOptions, walk, details, runner, expand, liveList, FORMS };
