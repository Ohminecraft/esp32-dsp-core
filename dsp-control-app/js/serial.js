/**
 * @file serial.js
 * @brief Serial port manager for Electron main process
 */

class SerialPortManager {
    constructor() {
        this._port = null;
        this._dataCallback = null;
        this._errorCallback = null;
        this._disconnectCallback = null;
        this._SerialPort = null;
        this.openMs = 4000;
        this.sendMs = 2000;
        this.closeMs = 1500;
    }

    async _loadSerialPort() {
        if (!this._SerialPort) {
            const { SerialPort } = require('serialport');
            this._SerialPort = SerialPort;
        }
    }

    async listPorts() {
        await this._loadSerialPort();
        const { SerialPort } = require('serialport');
        const ports = await SerialPort.list();
        return ports.map(p => ({
            path: p.path,
            manufacturer: p.manufacturer || '',
            vendorId: p.vendorId || '',
            productId: p.productId || ''
        }));
    }

    async connect(portPath, baudRate = 115200) {
        await this._loadSerialPort();
        if (this._port && this._port.isOpen) {
            await this.disconnect();
        }

        return new Promise((resolve, reject) => {
            const port = this._port = new this._SerialPort({
                path: portPath,
                baudRate: baudRate,
                dataBits: 8,
                stopBits: 1,
                parity: 'none',
                autoOpen: false
            });

            // Windows may not come back from opening while the device behind the port hangs or restarts
            let late = false;
            const timer = setTimeout(() => {
                late = true;
                if (this._port === port) this._port = null;
                reject(`${portPath} does not open`);
            }, this.openMs);

            port.open((err) => {
                clearTimeout(timer);
                if (late) {
                    if (!err) port.close(() => {});
                    return;
                }
                if (err) {
                    reject(err.message);
                    return;
                }

                // A port that was given up may close much later: it must not speak for the one opened since
                port.on('data', (data) => {
                    if (this._port === port && this._dataCallback) this._dataCallback(data);
                });

                port.on('error', (err) => {
                    if (this._port === port && this._errorCallback) this._errorCallback(err);
                });

                port.on('close', () => {
                    if (this._port === port && this._disconnectCallback) this._disconnectCallback();
                });

                resolve(true);
            });
        });
    }

    async disconnect() {
        const port = this._port;
        if (port && port.isOpen) {
            return new Promise((resolve) => {
                // Windows may hold the port until the device has read everything
                const timer = setTimeout(() => { if (this._port === port) this._port = null; resolve(true); }, this.closeMs);
                port.close(() => { clearTimeout(timer); resolve(true); });
            });
        }
        return true;
    }

    /**
     * Ends when the device has taken the bytes. A device that crashed keeps its USB port open but reads nothing, and
     * Windows waits for it without a limit. No drain(): it does the same on one of the four threads all files of the app need.
     */
    async send(buffer) {
        const port = this._port;
        if (!port || !port.isOpen) return false;
        return new Promise((resolve, reject) => {
            const timer = setTimeout(() => reject(new Error(`The device at ${port.path} does not read from its port`)), this.sendMs);
            port.write(buffer, (err) => {
                clearTimeout(timer);
                if (!err) resolve(true);
                else if (port.isOpen) reject(err.message);
                else resolve(false);            // the port was closed meanwhile, by the app or by unplugging: the close event tells that
            });
        });
    }

    isConnected() {
        return this._port ? this._port.isOpen : false;
    }

    onData(cb)       { this._dataCallback = cb; }
    onError(cb)      { this._errorCallback = cb; }
    onDisconnect(cb) { this._disconnectCallback = cb; }
}

module.exports = { SerialPortManager };
