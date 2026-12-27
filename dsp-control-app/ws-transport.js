/**
 * @file ws-transport.js
 * @brief WebSocket transport layer for Electron main process
 */

const WebSocket = require('ws');

class WsTransport {
    constructor() {
        this.ws = null;
        this.url = '';
        this.onDataCb = null;
        this.onDisconnectCb = null;
    }

    connect(url) {
        return new Promise((resolve, reject) => {
            if (this.ws) {
                this.ws.close();
                this.ws = null;
            }

            this.url = url;
            try {
                // A closed socket whose device does not answer lives on for 30 s: it must not speak for the one opened since
                const ws = this.ws = new WebSocket(url);
                ws.binaryType = 'arraybuffer';

                ws.on('open', () => {
                    resolve(true);
                });

                ws.on('message', (data) => {
                    if (this.ws === ws && this.onDataCb) {
                        // data is a Buffer in Node.js
                        this.onDataCb(new Uint8Array(data));
                    }
                });

                ws.on('close', () => {
                    if (this.ws !== ws) return;
                    this.ws = null;
                    if (this.onDisconnectCb) this.onDisconnectCb();
                });

                ws.on('error', (err) => {
                    reject(err);
                });
            } catch (e) {
                reject(e);
            }
        });
    }

    disconnect() {
        return new Promise((resolve) => {
            if (this.ws) {
                this.ws.close();
                this.ws = null;
            }
            resolve();
        });
    }

    send(dataArray) {
        return new Promise((resolve, reject) => {
            if (!this.ws || this.ws.readyState !== WebSocket.OPEN) {
                reject(new Error("WebSocket not connected"));
                return;
            }
            this.ws.send(new Uint8Array(dataArray), (err) => {
                if (err) reject(err);
                else resolve();
            });
        });
    }

    onData(cb) {
        this.onDataCb = cb;
    }

    onDisconnected(cb) {
        this.onDisconnectCb = cb;
    }
}

module.exports = WsTransport;
