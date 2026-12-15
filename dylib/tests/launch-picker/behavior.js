// Runs gatecheck's patched launch picker against a fake Steam client.
'use strict';
const fs = require('fs');
const path = require('path');

const files = process.argv.slice(2);
if (!files.length) { console.error('usage: behavior.js <patched.js>...'); process.exit(2); }

let failed = 0;
const ok = (name, cond, what) => {
  if (!cond) failed++;
  if (!cond || process.env.VERBOSE) console.log(`  ${cond ? 'PASS' : 'FAIL'}  [${name}] ${what}`);
};
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

function wrapper(src) {
  const head = src.indexOf('globalThis.MSCXLaunchOptions=');
  if (head < 0) throw new Error('no picker handle');
  const from = src.indexOf('l);', head) + 3;
  const to = src.slice(from).search(/async function {2}[\w$]+\(/);
  if (to < 0) throw new Error('no picker after the wrapper');
  return src.slice(from, from + to);
}

const ID = 2189718462;
const GAME = ((BigInt(ID) << 32n) | 0x02000000n).toString();
const ENTRIES = [
  { k: 'NOTPROTON_HUB', on: '1', l: 'Launcher', a: '' },
  { k: 'NOTPROTON_HUB', on: '1', l: 'A game', a: '--game=a' },
];

function client(js, { opts = 'NOTPROTON_HUB=1 %command%', json = JSON.stringify(ENTRIES), picker = true,
                      route = true, details = 'now', keep = 'yes', tool = '' } = {}) {
  const c = { runs: [], shown: [], asked: [], picks: [] };
  const d = { strLaunchOptions: opts, strCompatToolName: tool };
  globalThis.SteamClient = { Apps: {
    RunGame(...a) { c.runs.push(a); },
    GetLaunchOptionsForApp(id) { c.asked.push(id); return Promise.resolve([{ nIndex: 0, strDescription: 'client' }]); },
  } };
  globalThis.appDetailsStore = { RegisterForAppData(id, cb) {
    cb(details === 'now' ? d : undefined);
    if (details === 'later') setTimeout(() => cb(d), 20);
    return { unregister() {} };
  } };
  globalThis.MSCXRoute = route ? () => Promise.resolve(json) : undefined;
  globalThis.MSCXSpecifyRoute = keep === 'none' ? undefined : (r, id, a) => {
    c.picks.push([r, id, a]);
    return keep === 'no' ? Promise.reject('no transport') : Promise.resolve({ BSuccess: () => keep === 'yes', GetEResult: () => 2 });
  };
  globalThis.MSCXLaunchOptions = picker ? (t, list) => c.shown.push({ t, list }) : undefined;
  (0, eval)(js);
  return c;
}

const settle = ms => new Promise(r => setTimeout(r, ms));

function handles(name, src) {
  const pick = /globalThis\.MSCXLaunchOptions=\(t,l\)=>([\w$]+)\((\{ownerWindow:[^}]*\}),l\);/.exec(src);
  ok(name, pick, 'the picker handle is there');
  if (pick) {
    const calls = [];
    const shown = (t, l) => calls.push({ t, l });
    globalThis.SteamUIStore = { ActiveWindowInstance: { BrowserWindow: 'main' } };
    const handle = new Function(pick[1], `return (t,l)=>${pick[1]}(${pick[2]},l)`)(shown);
    handle({ appid: 1 }, ['x']);
    ok(name, calls[0]?.t.ownerWindow === 'main' && calls[0]?.t.appid === 1 && same(calls[0]?.l, ['x']),
       'the picker opens over the window Steam is using, like its own launches');
    handle({ appid: 1, ownerWindow: 'mine' }, []);
    ok(name, calls[1]?.t.ownerWindow === 'mine', 'a caller\'s own window wins');
    globalThis.SteamUIStore = undefined;
    handle({ appid: 1 }, []);
    ok(name, calls[2] && calls[2].t.ownerWindow === undefined, 'no UI store yet still opens the picker');
  }

  const reg = /"DefaultLaunchOption",\{get:\(\)=>\(d=>([\w$]+)\.createElement\(([\w$]+),\{details:d\}\)\)/.exec(src);
  ok(name, reg, 'the default launch option setting is handed out');
  if (reg) {
    const react = { createElement: (type, props) => ({ type, props }) };
    const setting = function DefaultLaunchOption() {};
    const make = new Function(reg[1], reg[2], `return d=>${reg[1]}.createElement(${reg[2]},{details:d})`)(react, setting);
    const el = make({ unAppID: ID });
    ok(name, el.type === setting && el.props.details.unAppID === ID, 'it renders Steam\'s own setting for the details given');
  }
  ok(name, /globalThis\.MSCXUI\?\.DefaultLaunchOption\?\.\([\w$]+\)\?\?null,/.test(src),
     'the shortcut page asks for it, and renders nothing when it isn\'t there');
}

// Exercise the code inserted into both Steam functions, stopping where Steam takes over.
async function portChoices(name, src, js) {
  const [, args, req, rows, body] = /async function  [\w$]+(\(([\w$]+),([\w$]+)\))\{(const npPending=.*?=np.list\}\})/.exec(src);
  const play = new Function(`return async function${args}{${body}return [${req},${rows}]}`)();
  const [, expr, details] = /,(?:[\w$]+)=(globalThis\.MSCXPortChoices\?\.\(([\w$]+)\.unAppID,npRaw,\2\)\?\.list\?\?npRaw),/.exec(src);
  const properties = new Function(details, 'npRaw', 'return ' + expr);
  const tool = 'np-port-42-DEMO';
  const list = ['Default', 'DXVK', 'No Workshop', 'Direct3D 9 Fallback']
    .map((strDescription, nIndex) => ({ strDescription, nIndex }));
  const picked = [], request = { appid: 42, continue: i => picked.push(i) };
  const detailsFor = { unAppID: 42, strCompatToolName: tool };
  client(js, { tool, details: 'later' });
  const [t, shown] = await play(request, list);
  ok(name, same(shown, [list[0], { ...list[2], nIndex: 1 }]), 'Play hides only the named Windows choices');
  ok(name, same(properties(detailsFor, list), shown), 'Properties and Play use the same remembered choice key');
  t.continue(1);
  ok(name, same(picked, [2]) && list[2].nIndex === 2, 'Play sends the original index and leaves Steam data alone');
  await play(request, list.slice(1));
  ok(name, same(picked, [2, 2]), 'a single remaining option starts without a picker');
  const none = [list[1], list[3]];
  ok(name, (await play(request, none))[1] === none && properties(detailsFor, none) === none,
     'an empty result restores Steam choices');
  const partial = list.slice(0, 3);
  const [partialRequest, partialList] = await play(request, partial);
  ok(name, same(partialList, shown) && same(properties(detailsFor, partial), shown),
     'a missing description does not prevent hiding the other match');
  partialRequest.continue(1);
  ok(name, same(picked, [2, 2, 2]), 'a partial match keeps the original launch index');
  let lookups = 0;
  globalThis.appDetailsStore.RegisterForAppData = (id, cb) => { lookups++; cb(detailsFor); };
  for (const absent of [undefined, [], [list[1]], [list[0], list[2]], [list[0], { nIndex: 1, strDescription: 'DXVK 2' }]]) {
    const [original, options] = await play(request, absent);
    ok(name, original === request && options === absent && properties(detailsFor, absent) === absent,
       'missing choices, partial names and single-entry lists stay untouched');
  }
  ok(name, lookups === 0, 'no matching option means no wait for app details');
  ok(name, (await play({ ...request, appid: 421 }, list))[1] === list, 'unrelated games keep their options');
  const shared = [...list, { strDescription: 'Renderer', nIndex: 4 }];
  for (const tool of ['np-port-any-SHARED', 'np-port-43-SHARED']) {
    client(js, { tool });
    const [, options] = await play({ ...request, appid: 43 }, shared);
    ok(name, same(options, list) && same(properties({ unAppID: 43, strCompatToolName: tool }, shared), list),
       'shared and file-detected ports filter the selected game without a configured AppID');
  }
  for (const other of ['notproton', 'np-native', 'np-port-42-OTHER', '']) {
    client(js, { tool: other });
    ok(name, (await play(request, list))[1] === list &&
       properties({ ...detailsFor, strCompatToolName: other }, list) === list, 'switching tools restores the full list');
  }
}

async function run(file) {
  const name = path.basename(file);
  const src = fs.readFileSync(file, 'utf8');
  handles(name, src);
  const js = wrapper(src);
  const quiet = console.error;
  await portChoices(name, src, js);

  let c = client(js);
  const list = await SteamClient.Apps.GetLaunchOptionsForApp(ID);
  ok(name, same(list.map(o => [o.nIndex, o.strDescription]), [[0, 'Launcher'], [1, 'A game']]),
     'a shortcut with its row on reports the choices as launch options');
  ok(name, same(await SteamClient.Apps.GetLaunchOptionsForApp(ID), list),
     'the same list each time, so the choice Steam remembers keeps its key');
  ok(name, same(await SteamClient.Apps.GetLaunchOptionsForApp(220240), [{ nIndex: 0, strDescription: 'client' }])
           && same(c.asked, [220240]), 'a Steam game asks the client');

  c = client(js);
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  ok(name, c.shown.length === 1 && c.runs.length === 0, 'Play opens Steam\'s picker and waits');
  ok(name, c.shown[0]?.t.appid === ID && same(c.shown[0]?.list, list), 'the picker gets the shortcut and its list');
  c.shown[0]?.t.continue(1);
  ok(name, c.runs.length === 0, 'nothing starts before NotProton has the pick');
  await settle(5);
  ok(name, same(c.picks, [['NotProton.PluginLaunchPick#1', ID, '--game=a']]) &&
           same(c.runs, [[GAME, '', -1, 7]]), 'the pick goes to NotProton, then the shortcut starts');
  c.shown[0]?.t.continue(0);
  await settle(5);
  ok(name, same(c.picks[1], ['NotProton.PluginLaunchPick#1', ID, '']) && same(c.runs[1], [GAME, '', -1, 7]),
     'a choice without arguments clears any earlier pick and starts');

  console.error = () => {};
  for (const keep of ['no', 'refused']) {
    c = client(js, { keep });
    SteamClient.Apps.RunGame(GAME, '', -1, 7);
    await settle(5);
    c.shown[0]?.t.continue(1);
    await settle(5);
    ok(name, same(c.runs, [[GAME, '', -1, 7]]), `a pick NotProton ${keep === 'no' ? 'never got' : 'refused'} still starts the shortcut`);
  }
  console.error = quiet;

  c = client(js, { details: 'later' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(60);
  ok(name, c.shown.length === 1 && c.runs.length === 0, 'details still loading are waited for');

  const timer = globalThis.setTimeout;
  globalThis.setTimeout = (fn, ms, ...a) => timer(fn, ms >= 1000 ? 0 : ms, ...a);
  c = client(js, { details: 'never' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(20);
  globalThis.setTimeout = timer;
  ok(name, c.shown.length === 0 && c.runs.length === 1, 'details that never come mean a plain launch');

  c = client(js, { opts: 'OTHER=1 %command%' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  ok(name, c.shown.length === 0 && c.runs.length === 1 &&
           (await SteamClient.Apps.GetLaunchOptionsForApp(ID))[0].strDescription === 'client',
     'a row switched off changes nothing');

  c = client(js, { opts: '%command% NOTPROTON_HUB=1' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  ok(name, c.shown.length === 0, 'KEY=1 after %command% is an argument, not the row');

  c = client(js, { opts: "NOTPROTON_HUB='1' %command%", json: JSON.stringify([ENTRIES[1]]) });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  ok(name, c.shown.length === 0 && same(c.picks, [['NotProton.PluginLaunchPick#1', ID, '--game=a']])
           && same(c.runs, [[GAME, '', -1, 7]]), 'a single choice is used without a picker');
  ok(name, (await SteamClient.Apps.GetLaunchOptionsForApp(ID))[0].strDescription === 'client',
     'and Properties keeps the client\'s list');

  c = client(js);
  SteamClient.Apps.RunGame('220240', '', -1, 7);
  ok(name, c.shown.length === 0 && same(c.runs, [['220240', '', -1, 7]]), 'a Steam game starts straight away');

  c = client(js);
  SteamClient.Apps.RunGame(GAME, '-x', -1, 7);
  ok(name, same(c.runs, [[GAME, '-x', -1, 7]]), 'a launch that already has arguments starts straight away');

  c = client(js, { picker: false });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  ok(name, c.runs.length === 1, 'no picker to hand means a plain launch');

  c = client(js, { keep: 'none' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  ok(name, c.runs.length === 1 && c.shown.length === 0, 'nowhere to hand the pick means a plain launch');

  c = client(js, { route: false });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  ok(name, c.shown.length === 0 && c.runs.length === 1, 'no NotProton route means a plain launch');

  console.error = () => {};
  c = client(js, { json: 'not json' });
  SteamClient.Apps.RunGame(GAME, '', -1, 7);
  await settle(5);
  console.error = quiet;
  ok(name, c.shown.length === 0 && c.runs.length === 1, 'a bad answer means a plain launch');

  const translated = JSON.stringify([
    { k: 'NOTPROTON_HUB', on: '1', l: 'Launcher', a: '', tr: { 'zh-hans': '启动器', pt: 'Iniciador' } },
    { k: 'NOTPROTON_HUB', on: '1', l: 'A game', a: '--game=a',
      tr: { ja: 'ゲーム', no: 'Et spill', es: 'Un juego', 'pt-br': 'Um jogo' } },
  ]);
  for (const [lang, want] of [
    ['schinese', ['启动器', 'A game']],
    ['zh-CN', ['启动器', 'A game']],
    ['zh', ['启动器', 'A game']],
    ['tchinese', ['Launcher', 'A game']],
    ['zh-TW', ['Launcher', 'A game']],
    ['zh-HK', ['Launcher', 'A game']],
    ['pt-BR', ['Iniciador', 'Um jogo']],
    ['portuguese', ['Iniciador', 'Um jogo']],
    ['latam', ['Launcher', 'Un juego']],
    ['norwegian', ['Launcher', 'Et spill']],
    ['ja', ['Launcher', 'ゲーム']],
    ['', ['Launcher', 'A game']],
  ]) {
    globalThis.document = { documentElement: { lang } };
    client(js, { json: translated });
    const names = (await SteamClient.Apps.GetLaunchOptionsForApp(ID)).map(o => o.strDescription);
    ok(name, same(names, want), `in ${lang || 'no language'}, the choices read ${want.join(', ')}`);
  }
  delete globalThis.document;

  c = client(js);
  const wrapped = SteamClient.Apps.RunGame;
  (0, eval)(js);
  ok(name, SteamClient.Apps.RunGame === wrapped, 'a second copy of the script wraps nothing twice');
}

(async () => {
  for (const f of files) await run(f);
  if (failed) process.exit(1);
  console.log(`==> launch picker: ${files.length} patched file(s) behave`);
})();
