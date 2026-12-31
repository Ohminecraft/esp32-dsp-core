/**
 * out-tabs.js — the tab bar: Schematic (always there), System and CLI, which only appear when the connected firmware has them.
 * A tab registers its container element; this file only shows and hides containers.
 */

const outTabs = new Map();      // key -> { btn, view, onShow, present }
let outTabBar = null;
let outTabActive = 'schem';

/** Add a tab. `view` is its container element, hidden until the tab is shown. The first one is always there. */
export function registerOutTab(key, label, view, onShow) {
    const main = document.getElementById('main-content');
    if (!outTabBar) {
        outTabBar = document.createElement('div');
        outTabBar.id = 'out-tabs';
        outTabBar.className = 'out-tabs';
        main.insertBefore(outTabBar, main.firstChild);
    }
    const first = outTabs.size === 0;
    const btn = document.createElement('button');
    btn.className = 'out-tab' + (first ? ' active' : '');
    btn.dataset.view = key;
    btn.textContent = label;
    btn.addEventListener('click', () => showOutTab(key));
    btn.style.display = view.style.display = first ? '' : 'none';
    outTabBar.appendChild(btn);
    outTabs.set(key, { btn, view, onShow, present: first });
}

/** Show or hide a tab button (the firmware reported the feature or not). */
export function setOutTabPresent(key, present) {
    const t = outTabs.get(key);
    if (!t) return;
    t.present = !!present;
    t.btn.style.display = t.present ? '' : 'none';
    if (!t.present && outTabActive === key) showOutTab('schem');
}

export function showOutTab(key) {
    if (!outTabs.get(key)?.present) return;
    outTabActive = key;
    outTabs.forEach((t, k) => {
        t.view.style.display = k === key ? '' : 'none';
        t.btn.classList.toggle('active', k === key);
    });
    outTabs.get(key).onShow?.();
}

export function getActiveOutTab() { return outTabActive; }
