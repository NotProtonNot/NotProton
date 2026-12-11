'use strict';
// Plugin rows in Steam's language, from their .lang files.
const assert = require('node:assert/strict');
const { panel, walk, details, FORMS } = require('./harness');

const emit = process.argv[2];
if (!emit) throw new Error('usage: plugin-translations.js <emit>');

const FEATS = `[
  {k:"NOTPROTON_HUD",l:"Hud",on:"1",off:"",dep:"",d:"Draws a HUD.",gr:"Tools",dn:["Ctrl+H hides it."],
   tr:{"zh-hans":{l:"抬头显示",d:"绘制抬头显示。",gr:"工具",dn:["按 Ctrl+H 隐藏。"]},"pt":{l:"Painel"},"no":{l:"Skjerm"}}},
  {k:"NOTPROTON_ENV_HUD_POS",l:"Position",on:"1",off:"",dep:"NOTPROTON_HUD",d:"",gr:"Tools",ty:"choice",
   ch:[{v:"tl",l:"Top left"},{v:"tr",l:"Top right"}],tr:{"zh-hans":{ch:{"tl":"左上"}}}},
  {k:"NOTPROTON_PLAIN",l:"Plain",on:"1",off:"",dep:"",d:"",gr:"Tools"}
]`;
const READY = '{"NOTPROTON_HUD":1,"NOTPROTON_ENV_HUD_POS":1,"NOTPROTON_PLAIN":1}';
const doc = lang => ({ document: { documentElement: { lang } } });

// Descriptions can be elements, with the on-notes inside.
const strings = x => typeof x === 'string' ? [x] : Array.isArray(x) ? x.flatMap(strings)
  : x && x.props ? [x.props.label, x.props.description, x.props.children].flatMap(strings) : [];
const texts = nodes => nodes.flatMap(strings);
const options = nodes => nodes.filter(n => n.type === 'Dropdown')
  .flatMap(n => n.props.rgOptions.map(o => o.label));

for (const form of Object.keys(FORMS)) {
  for (const [globals, want] of [
    [doc('schinese'), { hud: '抬头显示', desc: '绘制抬头显示。', group: '工具', pos: 'Position', tl: '左上' }],
    [doc('zh-Hans-CN'), { hud: '抬头显示', desc: '绘制抬头显示。', group: '工具', pos: 'Position', tl: '左上' }],
    [doc('pt-BR'), { hud: 'Painel', desc: 'Draws a HUD.', group: 'Tools', pos: 'Position', tl: 'Top left' }],
    [doc('zh-TW'), { hud: 'Hud', desc: 'Draws a HUD.', group: 'Tools', pos: 'Position', tl: 'Top left' }],
    [doc('norwegian'), { hud: 'Skjerm', desc: 'Draws a HUD.', group: 'Tools', pos: 'Position', tl: 'Top left' }],
    [doc('en'), { hud: 'Hud', desc: 'Draws a HUD.', group: 'Tools', pos: 'Position', tl: 'Top left' }],
  ]) {
    const { render } = panel(emit, form, globals, { ready: READY, feats: FEATS });
    const nodes = walk(render({ details: details('NOTPROTON_HUD=1 %command%') }));
    const all = texts(nodes);
    const lang = globals.document.documentElement.lang;
    assert(all.includes(want.hud), `${form} ${lang}: the row reads ${want.hud}`);
    assert(all.includes(want.desc), `${form} ${lang}: its description reads ${want.desc}`);
    if (want.hud === '抬头显示') assert(all.includes('按 Ctrl+H 隐藏。'), `${form} ${lang}: so does its on-note`);
    assert(all.includes(want.group), `${form} ${lang}: its group reads ${want.group}`);
    if (want.group !== 'Tools') {
      assert(!all.includes('Tools'), `${form} ${lang}: and a row whose group wasn't translated stays in it`);
    }
    assert(all.includes(want.pos), `${form} ${lang}: an untranslated label stays`);
    assert(options(nodes).includes(want.tl), `${form} ${lang}: the choice reads ${want.tl}`);
    assert(options(nodes).includes('Top right'), `${form} ${lang}: an untranslated choice stays`);
    assert(all.includes('Plain'), `${form} ${lang}: a row without translations stays`);
  }
}
{
  const fs = require('node:fs');
  const path = require('node:path');
  const lines = fs.readFileSync(path.join(__dirname, '..', 'conf-fixtures', 'LANG_EXPECTED'), 'utf8').split('\n');
  let checked = 0;
  for (const line of lines) {
    const m = /^== \S+\/(\S+)\.lang (\S+)$/.exec(line);
    if (!m) continue;
    const feats = `[{k:"NOTPROTON_X",l:"Untranslated",on:"1",off:"",dep:"",d:"",tr:{${JSON.stringify(m[2])}:{l:"Picked"}}}]`;
    const { render } = panel(emit, 'component', doc(m[1]), { ready: '{"NOTPROTON_X":1}', feats });
    const all = texts(walk(render({ details: details('%command%') })));
    assert(all.includes('Picked'), `${m[1]} picks ${m[2]}`);
    checked++;
  }
  assert(checked >= 8, 'LANG_EXPECTED has file names to check');
}
console.log('==> plugin translations: rows follow Steam\'s language');
