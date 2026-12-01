"""Run in the graphical session that is shared by QtRemoteDesktop."""
import gi

gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gdk, Gtk


class Panel(Gtk.DrawingArea):
    def __init__(self):
        super().__init__()
        self.level = 0
        self.add_events(Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.BUTTON_MOTION_MASK
                        | Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        self.connect('draw', self.draw_panel)
        self.connect('motion-notify-event', self.move_pointer)
        # Consume the click so the window manager does not begin a window drag.
        for event in ('button-press-event', 'button-release-event'):
            self.connect(event, lambda *_: True)

    def move_pointer(self, widget, event):
        level = min(7, max(0, int(event.x * 8 / self.get_allocated_width())))
        if level != self.level:
            self.level = level
            self.queue_draw()
        return True

    def draw_panel(self, widget, ctx):
        w, h = self.get_allocated_width(), self.get_allocated_height()
        ctx.set_source_rgb(.04, .73, .58)
        ctx.paint()
        for level in range(8):
            shade = (32 + 26 * level) / 255
            ctx.set_source_rgb(shade, shade, shade)
            ctx.rectangle(w*(level+.15)/8, h*.13, w*.70/8, h*.08)
            ctx.fill()
        shade = (32 + 26 * self.level) / 255
        ctx.set_source_rgb(shade, shade, shade)
        ctx.rectangle(w*.25, h*.32, w*.5, h*.35)
        ctx.fill()


window = Gtk.Window(title='Remote desktop latency')
window.set_default_size(480, 230)
window.add(Panel())
window.connect('destroy', Gtk.main_quit)
window.show_all()
window.present()
Gtk.main()
