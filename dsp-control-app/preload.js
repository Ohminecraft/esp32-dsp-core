/**
 * @file preload.js
 * @brief Context bridge: what the page may ask of the main process. In a browser none of it is there
 */

const { contextBridge, ipcRenderer } = require('electron');

contextBridge.exposeInMainWorld('serialAPI', {
    listPorts:   ()                     => ipcRenderer.invoke('serial:list-ports'),
    connect:     (port, baud)           => ipcRenderer.invoke('serial:connect', port, baud),
    disconnect:  ()                     => ipcRenderer.invoke('serial:disconnect'),
    send:        (frameArray)           => ipcRenderer.invoke('serial:send', frameArray),
    isConnected: ()                     => ipcRenderer.invoke('serial:is-connected'),

    onData:         (cb) => ipcRenderer.on('serial:data', (_, data) => cb(data)),
    onError:        (cb) => ipcRenderer.on('serial:error', (_, msg) => cb(msg)),
    onDisconnected: (cb) => ipcRenderer.on('serial:disconnected', () => cb()),
});

contextBridge.exposeInMainWorld('wsAPI', {
    connect:     (url)        => ipcRenderer.invoke('ws:connect', url),
    disconnect:  ()           => ipcRenderer.invoke('ws:disconnect'),
    send:        (frameArray) => ipcRenderer.invoke('ws:send', frameArray),

    onData:         (cb) => ipcRenderer.on('ws:data', (_, data) => cb(data)),
    onDisconnected: (cb) => ipcRenderer.on('ws:disconnected', () => cb()),
});

// Devices in the network, see discover.js
contextBridge.exposeInMainWorld('netAPI', {
    find:     (what) => ipcRenderer.invoke('net:find', what),
    stop:     ()     => ipcRenderer.invoke('net:stop'),

    onFound:  (cb) => ipcRenderer.on('net:found', (_, device) => cb(device)),
    onTrying: (cb) => ipcRenderer.on('net:trying', (_, addresses) => cb(addresses)),
});

// Firmware updates, see firmware/index.js. Each answers { result } or { error, bootButton }
contextBridge.exposeInMainWorld('firmwareAPI', {
    list:    (channel, installed, again) => ipcRenderer.invoke('firmware:list', channel, installed, again),
    look:    (port)  => ipcRenderer.invoke('firmware:look', port),
    install: (order) => ipcRenderer.invoke('firmware:install', order),
    cancel:  ()      => ipcRenderer.invoke('firmware:cancel'),
    notes:   (tag)   => ipcRenderer.invoke('firmware:notes', tag),

    onProgress: (cb) => ipcRenderer.on('firmware:progress', (_, progress) => cb(progress)),
});
