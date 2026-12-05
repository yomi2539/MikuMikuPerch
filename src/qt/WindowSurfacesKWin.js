// SPDX-License-Identifier: GPL-3.0-only
// Injected constants identify the pet's private DBus connection and script instance.
// KWin reports both Wayland and XWayland frames in compositor logical coordinates.
let lastOwnerCheck = 0;
function checkOwner() {
    if (Date.now() - lastOwnerCheck > 10000) {
        lastOwnerCheck = Date.now();
        callDBus("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                 "NameHasOwner", busName, live => {
            if (!live) callDBus("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting",
                                "unloadScript", scriptName);
        });
    }
}
let onThisCompositor = false;
let previousFrames;
function snapshot() {
    checkOwner();
    // Another X server (e.g. a nested desktop) can share the same session bus.
    // Use this compositor only when it actually manages a window of this process.
    if (!onThisCompositor) onThisCompositor = workspace.windowList().some(w => w.pid === petPid);
    if (!onThisCompositor) return;
    const windows = [];
    const desktop = workspace.currentDesktop;
    const activity = workspace.currentActivity;
    for (const w of Array.from(workspace.stackingOrder).reverse()) {
        if (workspace.showingDesktop) break;
        if (!(w.normalWindow || w.dialog) || w.pid === petPid || w.minimized || w.deleted ||
            w.skipSwitcher || w.desktops.length && !w.desktops.includes(desktop) ||
            w.activities.length && !w.activities.includes(activity)) continue;
        const f = w.frameGeometry, o = w.output;
        if (!o) continue;
        const g = o.geometry;
        windows.push([String(w.internalId), f.x, f.y, f.width, f.height, w.active,
                      o.name, g.x, g.y, g.width, g.height, w.fullScreen]);
    }
    const encoded=JSON.stringify(windows);
    if(encoded===previousFrames) return;
    previousFrames=encoded;
    callDBus(busName, objectPath, "org.mikumiku.perch.WindowSurfaces", "updateFrames", encoded);
}
function observe(w) {
    if (!w || w.pid === petPid || !(w.normalWindow || w.dialog)) return;
    for (const signal of [w.frameGeometryChanged, w.minimizedChanged, w.desktopsChanged,
                          w.activitiesChanged, w.fullScreenChanged]) if (signal) signal.connect(snapshot);
}
// Reordering the pet itself is rare; moving the pet does not send window updates.
workspace.windowAdded.connect(w => { observe(w); snapshot(); });
workspace.windowRemoved.connect(snapshot);
workspace.windowActivated.connect(snapshot);
if (workspace.stackingOrderChanged) workspace.stackingOrderChanged.connect(snapshot);
if (workspace.showingDesktopChanged) workspace.showingDesktopChanged.connect(snapshot);
workspace.currentDesktopChanged.connect(snapshot);
workspace.currentActivityChanged.connect(snapshot);
workspace.windowList().forEach(observe);
snapshot();

// xdg_toplevel has no global-position requests. Only an explicitly native Wayland pet
// uses this bridge. Match its private instance title AND PID; no other frame is modified.
if (nativeTitle.length) {
    const timer = new QTimer();
    let busy = false, idle = 0, managed, suppressed, previousOpacity;
    function locate(w) {
        if (w && w.pid === petPid && (w.captionNormal === nativeTitle || w.caption === nativeTitle)) {
            managed = w;
            idle = 0;
            timer.interval = 24;
        }
    }
    workspace.windowList().forEach(locate);
    workspace.windowAdded.connect(locate);
    workspace.windowRemoved.connect(w => { if (w === managed) managed = null; });
    timer.timeout.connect(() => {
        checkOwner();
        if (busy) return;
        if (!managed) {
            workspace.windowList().forEach(locate);
            if (!managed) {
                timer.interval = 250;
                return;
            }
        }
        const w = managed, f = w.frameGeometry, o = w.output;
        if (!o || !f.width || !f.height) return;
        const g = o.geometry;
        const cursor = workspace.cursorPos;
        const state = [f.x,f.y,f.width,f.height,o.name,g.x,g.y,g.width,g.height,cursor.x,cursor.y];
        busy = true;
        callDBus(busName,objectPath,"org.mikumiku.perch.WindowSurfaces","placement", JSON.stringify(state), result => {
            busy = false;
            if (!managed || managed !== w || !result) return;
            const request = JSON.parse(result);
            if (request[4] && suppressed !== w) {
                previousOpacity = w.opacity;
                suppressed = w;
                w.opacity = 0;
            } else if (!request[4] && suppressed === w) {
                w.opacity = previousOpacity;
                suppressed = null;
            }
            if (w.keepAbove !== request[2]) w.keepAbove = request[2];
            if (Math.abs(f.x-request[0])>.5 || Math.abs(f.y-request[1])>.5) {
                w.frameGeometry = {x:request[0], y:request[1], width:f.width, height:f.height};
                idle=0;
            } else ++idle;
            timer.interval = idle>8 && !request[3] ? 90 : 16;
        });
    });
    timer.start(24);
}
