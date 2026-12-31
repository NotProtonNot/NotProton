// Run through gatecheck first. Only the two loop fragments depend on Steam's
// minified names. The rest simulates resize events, without a Steam session.
'use strict';
const assert = require('node:assert/strict');
const saved = new Map(), events = [];
globalThis.g_PopupManager = {
    GetRestoreDetails(key) { return saved.get(key); },
    SetRestoreDetails(key, value) { assert.equal(value, ''); saved.delete(key); }
};
const browsers = {
    m_mapBrowserInfo: new Map(),
    update(list) {
        const pending = new Set([1]), key = info => info.m_gameID;
        for(let w of list){pending.delete(w.unPID);let chat={m_unPID:w.unPID,
            mode: w.eUIMode};
            events.push('chat');
        }
        for (let d of list) {
            let info = {m_gameID:d.gameID,m_eUIMode:d.eUIMode},id=key(info);pending.delete(id);let old=this.m_mapBrowserInfo.get(id);
            events.push('overview');
        }
        assert.equal(pending.size, 0);
    }
};
function resize(width, height, scale, visible) {
    events.length = 0;
    browsers.update([{unPID: 1, gameID: 1, nScreenWidth: width, nScreenHeight: height, flDisplayScale: scale}]);
    assert.deepEqual(events, visible ? ['chat', 'overview'] : []);
}
const friends = 'Overlay_2056x1329_PopupFriendsListDimensions';
const other = 'Overlay_3456x2234_PopupFriendsListDimensions';
const overview = 'OverlayPopup_GameOverview';
saved.set('PopupFriendsListDimensions', '1&x=0&y=0&w=4647&h=8224');
saved.set(other, '1&x=0&y=0&w=7811&h=13825');
saved.set(friends, '1&x=504&y=223&w=4647&h=8224');
saved.set(overview, '1&x=267&y=62&w=5140&h=6168');
resize(100, 65, 20.56, false);
assert.equal(saved.size, 4);
resize(2056, 1329, 1, true);
assert.deepEqual([...saved.keys()], ['PopupFriendsListDimensions', other]);
saved.set(friends, '1&x=688&y=282&w=2056&h=1329');
saved.set(overview, '1&x=68&y=150&w=350&h=475');
resize(2056, 1329, 1, true);
assert.equal(saved.has(friends), false);
saved.set(friends, '1&x=878&y=339&w=300&h=650');
resize(2056, 1329, undefined, true);
resize(100, 65, 34.56, false);
resize(3456, 2234, 1.8, true);
assert.deepEqual([...saved.keys()], ['PopupFriendsListDimensions', overview, friends]);
console.log('==> overlay: temporary surfaces skipped, invalid sizes reset, normal windows kept');
