/**
 * @file download.js
 * @brief Files of the user: a text becomes one, or they choose one.
 */

/** Gives a text to the user as a file, called `name` and the time. Returns the name of the file. */
export function downloadText(name, ending, text) {
    const d = new Date(), two = (v) => String(v).padStart(2, '0');
    const date = [d.getFullYear(), d.getMonth() + 1, d.getDate()].map(two).join(''), time = [d.getHours(), d.getMinutes(), d.getSeconds()].map(two).join('');
    const url = URL.createObjectURL(new Blob([text], { type: ending === 'json' ? 'application/json' : 'text/plain' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = `${name}-${date}-${time}.${ending}`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    return a.download;
}

let fileChoice = null;          // answers the last question: a browser without the event `cancel` never says that nothing was chosen

/**
 * The user chooses a file, null = none. Call it in the click itself: Safari on the iPhone opens nothing later than that, and
 * tells nobody. So nothing may be locked while this waits. what: marks the input, for tests
 */
export function chooseFile(accept, what) {
    fileChoice?.(null);
    return new Promise((resolve) => {
        const input = document.createElement('input');
        input.type = 'file';
        input.accept = accept;
        input.hidden = true;
        input.dataset[what] = '';
        const done = (f) => { if (fileChoice === done) fileChoice = null; input.remove(); resolve(f); };
        fileChoice = done;
        input.addEventListener('change', () => done(input.files[0] || null));
        input.addEventListener('cancel', () => done(null));
        document.body.appendChild(input);
        input.click();
    });
}
