/**
 * out-tabs.js — the tab bar above the module list:
 *   Main        Pre Gain, Pre EQ, Post Gain (Left/Right) and, with a sub output, Post Gain (Sub)
 *   Left Right  every other module of the main (stereo) chain
 *   Sub Out / BT Passthrough   extra tabs that only appear when the connected firmware has the feature
 *
 * "Main" and "Left Right" share the one #modules-list element: each accordion carries data-group="main"|"lr"
 * and the list's own data-group (set here) decides which ones are visible (css/style.css).
 * An extra tab registers its own container element; this file only shows/hides containers.
 */

const outTabs = new Map();      // key -> { btn, views: Element[], onShow, present }
let outTabBar = null;
let outTabActive = 'main';
let outTabList = null;

export function initOutTabs() {
    if (outTabBar) return outTabBar;
    const main = document.getElementById('main-content');
    const list = document.getElementById('modules-list');
    if (!main || !list) return null;
    outTabList = list;
    list.dataset.group = 'main';
    outTabBar = document.createElement('div');
    outTabBar.id = 'out-tabs';
    outTabBar.className = 'out-tabs';
    outTabBar.addEventListener('click', (e) => {
        const b = e.target.closest('.out-tab');
        if (b) showOutTab(b.dataset.view);
    });
    main.insertBefore(outTabBar, list);
    [['main', 'Main'], ['lr', 'Left Right']].forEach(([key, label], i) => {
        const btn = document.createElement('button');
        btn.className = 'out-tab' + (i === 0 ? ' active' : '');
        btn.dataset.view = key;
        btn.textContent = label;
        outTabBar.appendChild(btn);
        outTabs.set(key, { btn, views: [list], onShow: () => { list.dataset.group = key; }, present: true });
    });
    return outTabBar;
}

/** Add a tab. `view` is its container element (hidden until the tab is shown). */
export function registerOutTab(key, label, view, onShow) {
    if (!initOutTabs()) return;
    const btn = document.createElement('button');
    btn.className = 'out-tab';
    btn.dataset.view = key;
    btn.textContent = label;
    btn.style.display = 'none';
    outTabBar.appendChild(btn);
    view.style.display = 'none';
    outTabs.set(key, { btn, views: [view], onShow: onShow || null, present: false });
}

/** Show one more container together with an existing tab (e.g. the Sub Post Gain on the Main tab). */
export function addOutTabView(key, view) {
    if (!initOutTabs()) return;
    const t = outTabs.get(key);
    if (!t || t.views.includes(view)) return;
    t.views.push(view);
    view.style.display = key === outTabActive ? '' : 'none';
}

/** Show or hide a tab button (the firmware reported the feature or not). Main / Left Right are always there. */
export function setOutTabPresent(key, present) {
    const t = outTabs.get(key);
    if (!t || key === 'main' || key === 'lr') return;
    t.present = !!present;
    t.btn.style.display = t.present ? '' : 'none';
    if (!t.present && outTabActive === key) showOutTab('main');
}

export function showOutTab(key) {
    const t = outTabs.get(key);
    if (!t || !t.present) key = 'main';
    outTabActive = key;
    const show = new Set(outTabs.get(key).views);
    outTabs.forEach((v) => v.views.forEach(el => { el.style.display = show.has(el) ? '' : 'none'; }));
    outTabs.forEach((v, k) => v.btn.classList.toggle('active', k === key));
    const cur = outTabs.get(key);
    if (cur && cur.onShow) cur.onShow();
}

export function getActiveOutTab() { return outTabActive; }
