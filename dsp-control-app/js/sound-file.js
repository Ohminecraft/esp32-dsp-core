/**
 * @file sound-file.js
 * @brief The user chooses an audio file; it becomes what the device plays when it switches on or off, or when a Bluetooth device
 *        connects or disconnects or is waited for, or for the source (sound_player.h): 16-bit PCM at 48 kHz, one or two channels.
 */

const SOUND_FILE_RATE = 48000;

function chooseAudioFile() {
    return new Promise((resolve) => {
        const input = document.createElement('input');
        input.type = 'file';
        input.accept = 'audio/*,.wav,.mp3,.ogg,.flac,.m4a';
        input.hidden = true;
        input.dataset.sound = '';
        const done = (f) => { input.remove(); resolve(f); };
        input.addEventListener('change', () => done(input.files[0] || null));
        input.addEventListener('cancel', () => done(null));
        document.body.appendChild(input);
        input.click();
    });
}

/** { name, channels, pcm: Int16Array, cut: longer than what fits }, null = nothing chosen. Throws if it is no audio file. */
export async function pickSound(seconds) {
    const file = await chooseAudioFile();
    if (!file) return null;
    let audio;
    try { audio = await new OfflineAudioContext(1, 1, SOUND_FILE_RATE).decodeAudioData(await file.arrayBuffer()); }        // also converts the sample rate
    catch (e) { throw new Error(`${file.name}: not an audio file that can be read`); }
    const channels = Math.min(2, audio.numberOfChannels), frames = Math.min(audio.length, seconds * SOUND_FILE_RATE), cut = frames < audio.length;
    const pcm = new Int16Array(frames * channels), fade = SOUND_FILE_RATE / 20;
    for (let c = 0; c < channels; c++) {
        const x = audio.getChannelData(c);
        for (let i = 0; i < frames; i++) {
            const gain = cut ? Math.min(1, (frames - 1 - i) / fade) : 1;
            pcm[i * channels + c] = Math.round(Math.max(-1, Math.min(1, x[i] * gain)) * 32767);
        }
    }
    return { name: file.name, channels, pcm, cut };
}
