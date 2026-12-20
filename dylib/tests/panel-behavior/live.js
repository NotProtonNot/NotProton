'use strict';
const assert = require('node:assert/strict');
const { panel, walk, details, FORMS } = require('./harness');

const emit = process.argv[2];
if (!emit) throw new Error('usage: live.js <emit>');

const row = (k, l) => ({ k, l, on: '1', off: '', dep: '', d: '' });
const BAKED = JSON.stringify([row('NOTPROTON_OLD', 'Old plugin')]).replace(/"(\w+)":/g, '$1:');
const NEW = { s: 0, r: { NOTPROTON_NEW: 1 }, f: [row('NOTPROTON_NEW', 'New plugin')], v: [] };
const labels = ns => ns.filter(x => x.props && x.props.label).map(x => x.props.label);
const settle = () => new Promise(r => setImmediate(r));

function hooks() {
  const state = [];
  let at = 0;
  return {
    use: init => {
      const i = at++;
      if (!(i in state)) state[i] = init;
      return [state[i], v => { state[i] = typeof v === 'function' ? v(state[i]) : v; }];
    },
    effect: fn => {
      const i = at++;
      if (!(i in state)) { state[i] = true; fn(); }
    },
    render: fn => { at = 0; return walk(fn()); },
  };
}

function page(form, reply) {
  const h = hooks(), events = new EventTarget(), calls = [], errors = [];
  const g = {
    document: { documentElement: { lang: 'en' } },
    MSCXUseState: h.use, MSCXUseEffect: h.effect,
    addEventListener: events.addEventListener.bind(events),
    removeEventListener: events.removeEventListener.bind(events),
    dispatchEvent: events.dispatchEvent.bind(events),
    MSCXRoute: (route, id) => { calls.push([route, id]); return reply(); },
  };
  const { render } = panel(emit, form, g, { feats: BAKED });
  const show = () => labels(h.render(() => render({ details: details('') })));
  return { g, calls, errors, show };
}

(async () => {
  const error = console.error;
  for (const form of Object.keys(FORMS)) {
    {
      const g = { document: { documentElement: { lang: 'en' } } };
      const { render } = panel(emit, form, g, { feats: BAKED });
      const show = () => labels(walk(render({ details: details('') })));
      assert(show().includes('Old plugin'), `${form}: without hooks the list Steam started with renders`);
      g.MSCXLive = NEW;
      assert(show().includes('New plugin') && !show().includes('Old plugin'),
             `${form}: a refetched list replaces it`);
    }
    {
      const p = page(form, () => Promise.resolve(JSON.stringify(NEW)));
      p.g.MSCXPluginDefaults = { NOTPROTON_NEW: 1 };
      assert(p.show().includes('Old plugin'), `${form}: the first render shows the list Steam started with`);
      assert.deepEqual(p.calls, [['NotProton.GetPlugins#1', 0]], `${form}: opening asks for the list once`);
      await settle();
      const now = p.show();
      assert(now.includes('New plugin') && !now.includes('Old plugin'), `${form}: the answer re-renders the panel`);
      assert(!('MSCXPluginDefaults' in p.g), `${form}: and drops the defaults Settings saved before it, which it now carries`);
      assert.equal(p.calls.length, 1, `${form}: a re-render does not ask again`);
    }
    {
      const p = page(form, () => Promise.reject('result 2'));
      const logged = [];
      console.error = (...a) => logged.push(a.join(' '));
      p.show();
      await settle();
      console.error = error;
      assert(p.show().includes('Old plugin'), `${form}: a failed refetch keeps the list it had`);
      assert(logged.some(l => l.includes('the plugin list was not refreshed')), `${form}: and says so`);
      assert(!p.g.MSCXLiveBusy, `${form}: and can ask again`);
    }
  }
  for (const form of ['statement', 'statement-ui']) {
    const h = hooks(), events = new EventTarget(), id = 3420702832;
    let redraws = 0;
    const g = {
      document: { documentElement: { lang: 'en' } },
      MSCXUseState: init => { const [v, set] = h.use(init); return [v, n => { redraws++; set(n); }]; },
      MSCXUseEffect: h.effect,
      addEventListener: events.addEventListener.bind(events),
      removeEventListener: events.removeEventListener.bind(events),
      dispatchEvent: events.dispatchEvent.bind(events),
    };
    const { render, toolQuery } = panel(emit, form, g, { fexTools: ['notproton-fex'] });
    let stale = '', exe = '"/System/Applications/Calculator.app"';
    const show = () => h.render(() => render({ details: details('', { unAppID: id, strCompatToolName: stale,
      strShortcutExe: exe }) }));
    const pick = async (active, selected = active, dflt = 'notproton') => {
      redraws = 0;
      toolQuery([{ data: { selected_tool_identifier: selected, default_tool_identifier: dflt, aliases: [],
        tools: ['notproton', 'notproton-fex', 'notproton.none', 'fexmac']
          .map(name => ({ name, is_active: name === active })) } }, () => {}], id);
      await settle();
    };
    const fex = ns => labels(ns).includes('CPU Emulation');
    const shown = ns => labels(ns).includes('MSync');
    assert(!shown(show()), `${form}: no tool, no panel`);
    await pick('notproton-fex');
    assert.equal(redraws, 1, `${form}: the picker's first answer redraws the panel`);
    assert(fex(show()), `${form}: the panel shows the picked tool even if Steam's details are old`);
    await pick('notproton-fex');
    assert.equal(redraws, 0, `${form}: the same answer does not redraw it`);
    stale = 'notproton-fex';
    await pick('notproton');
    assert.equal(redraws, 1, `${form}: another tool redraws it`);
    assert(shown(show()) && !fex(show()), `${form}: and shows that tool's settings`);
    await pick('fexmac');
    assert(!shown(show()), `${form}: a tool from someone else shows no settings`);
    await pick('notproton.none');
    assert(!shown(show()), `${form}: turning the tool off hides the panel`);
    const app = exe;
    exe = '"/Games/a.exe"';
    assert(shown(show()), `${form}: but not for a Windows program`);
    exe = app;
    await pick('notproton-fex', '');
    assert(fex(show()), `${form}: the default entry shows the tool it runs under`);
    await pick('', '', '');
    assert(!shown(show()), `${form}: a default of nothing hides the panel`);
    await pick('', 'not-listed');
    assert(fex(show()), `${form}: with no active tool, Steam's details are used`);
  }
  console.log('PASS: the panel refetches plugins when it opens and re-renders with the answer');
})().catch(e => { console.error(e); process.exit(1); });
