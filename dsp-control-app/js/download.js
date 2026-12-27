/**
 * @file download.js
 * @brief Gives a text to the user as a file, called `name` and the time. Returns the name of the file.
 */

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
