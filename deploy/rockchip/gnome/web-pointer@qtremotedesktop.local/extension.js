'use strict';

const {Clutter, Gio, Meta} = imports.gi;
const service = 'org.qtremotedesktop.WebPointer';
const remotePointer = 'QtRemoteDesktop Virtual Pointer';
const remoteWheel = 'QtRemoteDesktop Virtual Wheel';

class WebPointer {
    enable() {
        this.seat = Clutter.get_default_backend().get_default_seat();
        this.tracker = Meta.CursorTracker.get_for_display(global.display);
        this.backend = Meta.get_backend();
        this.hidden = false;
        this.controlled = false;
        this.deviceSignal = this.backend.connect('last-device-changed', (_backend, device) => {
            if (!this.controlled || !device)
                return;
            const name = device.get_device_name();
            if (name === remotePointer || name === remoteWheel) {
                this.hide();
            } else if (device.get_device_type() !== Clutter.InputDeviceType.KEYBOARD_DEVICE) {
                this.restore(device.get_device_type() !== Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);
            }
        });
        this.watch = Gio.bus_watch_name(Gio.BusType.SESSION, service, Gio.BusNameWatcherFlags.NONE,
            () => {
                this.controlled = true;
                this.hide();
            },
            () => {
                this.controlled = false;
                this.restore(true);
            });
    }

    hide() {
        if (this.hidden)
            return;
        this.hidden = true;
        // Keep pointer focus and hover events while the GNOME sprite is hidden.
        this.seat.inhibit_unfocus();
        this.visibilitySignal = this.tracker.connect('visibility-changed', () => {
            if (this.tracker.get_pointer_visible())
                this.tracker.set_pointer_visible(false);
        });
        this.tracker.set_pointer_visible(false);
    }

    restore(visible) {
        if (!this.hidden)
            return;
        this.hidden = false;
        this.tracker.disconnect(this.visibilitySignal);
        this.tracker.set_pointer_visible(visible);
        this.seat.uninhibit_unfocus();
    }

    disable() {
        Gio.bus_unwatch_name(this.watch);
        this.backend.disconnect(this.deviceSignal);
        this.controlled = false;
        this.restore(true);
    }
}

function init() {
    return new WebPointer();
}
