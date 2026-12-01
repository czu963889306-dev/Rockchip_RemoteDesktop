"""Read or change the GNOME UI scale of the shared display in this session."""
import json
import sys

from gi.repository import Gio, GLib


def display_state(bus):
    serial, monitors, logical, props = call(bus, "GetCurrentState").unpack()
    if len(logical) != 1:
        raise ValueError("当前会话无法唯一确定共享的逻辑显示器")
    x, y, current, transform, primary, members, _ = logical[0]
    modes = {}
    for spec, available, properties in monitors:
        for mode in available:
            if mode[-1].get("is-current"):
                modes[tuple(spec)] = (mode, properties)
    allowed = None
    outputs = []
    for spec in members:
        if tuple(spec) not in modes:
            raise ValueError("未找到活动显示模式")
        mode, properties = modes[tuple(spec)]
        scales = {round(scale * 100): scale for scale in mode[5]}
        allowed = scales if allowed is None else {p: s for p, s in allowed.items() if p in scales}
        settings = {}
        if "is-underscanning" in properties:
            settings["underscanning"] = GLib.Variant("b", properties["is-underscanning"])
        outputs.append((spec[0], mode[0], settings))
    if not allowed:
        raise ValueError("当前显示模式没有可用的界面缩放档位")
    layout = {}
    if props.get("supports-changing-layout-mode"):
        layout["layout-mode"] = GLib.Variant("u", props["layout-mode"])
    return serial, (x, y, current, transform, primary, outputs), layout, allowed


def call(bus, method, args=None):
    name = "org.gnome.Mutter.DisplayConfig"
    return bus.call_sync(name, "/org/gnome/Mutter/DisplayConfig", name, method, args,
                         None, Gio.DBusCallFlags.NONE, 2500, None)


def main():
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    serial, monitor, layout, allowed = display_state(bus)
    if len(sys.argv) > 1:
        requested = int(sys.argv[1])
        if requested not in allowed:
            raise ValueError("当前显示模式不支持这个缩放比例")
        if round(monitor[2] * 100) != requested:
            x, y, _, transform, primary, outputs = monitor
            target = (x, y, allowed[requested], transform, primary, outputs)
            # Method 1 applies to the running session and preserves the saved login layout.
            args = GLib.Variant("(uua(iiduba(ssa{sv}))a{sv})", (serial, 1, [target], layout))
            call(bus, "ApplyMonitorsConfig", args)
            _, monitor, _, allowed = display_state(bus)
            if round(monitor[2] * 100) != requested:
                raise ValueError("GNOME 尚未应用请求的缩放比例")
    return {"current": round(monitor[2] * 100), "options": sorted(allowed)}


if __name__ == "__main__":
    try:
        print(json.dumps(main()))
    except (ValueError, GLib.Error) as error:
        print(json.dumps({"error": str(error)}))
        sys.exit(1)
