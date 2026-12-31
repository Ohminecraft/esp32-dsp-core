/**
 * @file main.js
 * @brief Electron main process: the window, and what a page cannot do: serial port, WebSocket, the search for devices, firmware updates
 */

const { app, BrowserWindow, dialog, ipcMain, net, shell } = require('electron');
const path = require('path');
const { SerialPortManager } = require('./js/serial');
const WsTransport = require('./ws-transport');
const discover = require('./discover');
const { create: createFirmware } = require('./firmware');

let mainWindow = null;
let serialManager = null;
let wsManager = null;
let firmware = null;
let search = null;              // AbortController while devices are looked for

const tell = (channel, ...args) => { if (mainWindow && !mainWindow.isDestroyed()) mainWindow.webContents.send(channel, ...args); };

function createWindow() {
    mainWindow = new BrowserWindow({
        width: 1400,
        height: 900,
        minWidth: 1100,
        minHeight: 650,
        backgroundColor: '#f0f2f5',
        titleBarStyle: 'hidden',
        titleBarOverlay: {
            color: '#ffffff',
            symbolColor: '#6b7280',
            height: 36
        },
        webPreferences: {
            preload: path.join(__dirname, 'preload.js'),
            nodeIntegration: false,
            contextIsolation: true
        }
    });

    mainWindow.loadFile('index.html');

    // A device whose firmware is half written does not start any more
    mainWindow.on('close', (e) => {
        if (!firmware?.writing()) return;
        const stay = dialog.showMessageBoxSync(mainWindow, { type: 'warning', buttons: ['Keep open', 'Close'], defaultId: 0, cancelId: 0, message: 'The firmware is being written', detail: 'If the app is closed now, the device does not start until the firmware is installed again.' });
        if (stay === 0) e.preventDefault();
    });

    if (process.argv.includes('--dev')) {
        mainWindow.webContents.openDevTools({ mode: 'detach' });
    }
}

app.whenReady().then(() => {
    serialManager = new SerialPortManager();
    wsManager = new WsTransport();

    // ─── Serial IPC Handlers ───────────────────────────────────────

    ipcMain.handle('serial:list-ports', async () => {
        return await serialManager.listPorts();
    });

    ipcMain.handle('serial:connect', async (event, portPath, baudRate) => {
        if (firmware.busy()) throw new Error('The firmware is being installed');
        return await serialManager.connect(portPath, baudRate || 115200);
    });

    ipcMain.handle('serial:disconnect', async () => {
        return await serialManager.disconnect();
    });

    ipcMain.handle('serial:send', async (event, frameArray) => {
        return await serialManager.send(Buffer.from(frameArray));
    });

    ipcMain.handle('serial:is-connected', () => {
        return serialManager.isConnected();
    });

    // Forward received data to renderer
    serialManager.onData((data) => {
        if (mainWindow && !mainWindow.isDestroyed()) {
            mainWindow.webContents.send('serial:data', Array.from(data));
        }
    });

    serialManager.onError((err) => {
        if (mainWindow && !mainWindow.isDestroyed()) {
            mainWindow.webContents.send('serial:error', err.message);
        }
    });

    serialManager.onDisconnect(() => {
        if (mainWindow && !mainWindow.isDestroyed()) {
            mainWindow.webContents.send('serial:disconnected');
        }
    });

    // ─── WebSocket IPC Handlers ───────────────────────────────────────

    ipcMain.handle('ws:connect', async (event, url) => {
        return await wsManager.connect(url);
    });

    ipcMain.handle('ws:disconnect', async () => {
        return await wsManager.disconnect();
    });

    ipcMain.handle('ws:send', async (event, frameArray) => {
        return await wsManager.send(frameArray);
    });

    wsManager.onData((data) => {
        if (mainWindow && !mainWindow.isDestroyed()) {
            mainWindow.webContents.send('ws:data', Array.from(data));
        }
    });

    wsManager.onDisconnected(() => {
        if (mainWindow && !mainWindow.isDestroyed()) {
            mainWindow.webContents.send('ws:disconnected');
        }
    });

    // ─── Devices in the network ───────────────────────────────────────

    ipcMain.handle('net:find', async (event, what) => {
        search?.abort();
        const mine = search = new AbortController();
        const devices = await discover.find({ ...what, found: (d) => tell('net:found', d), trying: (addresses) => tell('net:trying', addresses) }, mine.signal).catch(() => []);
        if (search === mine) search = null;
        return devices;
    });

    ipcMain.handle('net:stop', () => { search?.abort(); });

    // ─── Firmware ─────────────────────────────────────────────────────

    // An Error loses everything but its text on the way to the page
    const answer = (job) => async (event, ...args) => { try { return { result: await job(...args) }; } catch (e) { return { error: e.message, bootButton: !!e.bootButton }; } };
    firmware = createFirmware({ fetch: (...args) => net.fetch(...args), serial: () => require('serialport').SerialPort, release: () => serialManager.disconnect(), progress: (p) => tell('firmware:progress', p) });
    ipcMain.handle('firmware:list', answer((channel, installed, again) => firmware.list(channel, installed, again)));
    ipcMain.handle('firmware:look', answer((port) => firmware.look(port)));
    ipcMain.handle('firmware:install', answer((order) => firmware.install(order)));
    ipcMain.handle('firmware:cancel', () => firmware.cancel());
    ipcMain.handle('firmware:notes', async (event, tag) => {
        const page = await firmware.page(tag);
        if (page) shell.openExternal(page);
    });

    createWindow();

    app.on('activate', () => {
        if (BrowserWindow.getAllWindows().length === 0) createWindow();
    });
});

app.on('window-all-closed', () => {
    if (serialManager) serialManager.disconnect();
    if (wsManager) wsManager.disconnect();
    if (process.platform !== 'darwin') app.quit();
});
