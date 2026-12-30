/**
 * @file link-watch.js
 * @brief Does the device still answer? The app asks it something every 2 s, so silence means that it hangs, restarts or is gone.
 *        A USB port stays open through all of that and tells nothing. No page and no clock in here.
 */
export class LinkWatch {
    QUIET_MS = 6000;        // three questions without an answer
    LOST_MS = 15000;        // a restart takes less
    #last = null; #state = '';

    start(now) { this.#last = now; this.#state = ''; }
    stop() { this.#last = null; }

    /** A frame came. true: the first one after a silence, so the device may have started again */
    heard(now) {
        if (this.#last === null) return false;
        const back = this.#state === 'quiet';
        this.#last = now;
        this.#state = '';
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
