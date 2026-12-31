/**
 * @file link-watch.js
 * @brief Does the device still answer? The app asks it something every 2 s, so silence means that it hangs, restarts or is gone.
 *        A USB port stays open through all of that and tells nothing. No page and no clock in here.
 */
export class LinkWatch {
    QUIET_MS = 6000;        // three questions without an answer
    LOST_MS = 15000;        // a restart takes less
    RESTART_MS = 1000;      // told to restart, the device goes down before that and needs longer to come back
    #last = null; #state = ''; #again = null;

    start(now) { this.#last = now; this.#state = ''; this.#again = null; }
    stop() { this.#last = null; }

    /** The device was told to restart. It may be back before the silence is one */
    restarts(now) { this.#again = now + this.RESTART_MS; }

    /** A frame came. true: the first one after a silence or a restart, so the settings may be others than the app shows */
    heard(now) {
        if (this.#last === null) return false;
        const again = this.#again !== null && now >= this.#again;
        const back = again || this.#state === 'quiet';
        this.#last = now;
        this.#state = '';
        if (again) this.#again = null;
        return back;
    }
    /** To call every second: 'quiet' or 'lost' at the moment it becomes so, else '' */
    check(now) {
        if (this.#last === null) return '';
        const ms = now - this.#last;
        if (ms >= this.LOST_MS) { this.stop(); return 'lost'; }
        if (ms >= this.QUIET_MS && !this.#state) { this.#state = 'quiet'; return 'quiet'; }
        return '';
    }
}
