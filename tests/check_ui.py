"""Accessibility check of Berry Burst Radio on the private display (run by run-private-display-test.sh).

It reads the app the way a screen reader does, through AT-SPI: every page is opened with its key, every
focusable control must have a name, Tab must reach the controls, F6 must move between the sidebar, the page and
the player bar, and announcements (What's Playing, Ctrl+I) must arrive as object:announcement events.
Keys go to the private display only (DISPLAY is checked first).
"""
import os
import subprocess
import sys
import threading
import time

import gi

gi.require_version("Atspi", "2.0")
from gi.repository import Atspi, GLib  # noqa: E402

DISPLAY = os.environ.get("DISPLAY", "")
if DISPLAY in ("", ":0", ":0.0", ":1"):
    sys.exit("refusing to send keys: DISPLAY is not the private test display")

failures = []
announcements = []
focus_log = []


def fail(msg):
    failures.append(msg)
    print("FAIL:", msg, flush=True)


def key(*keys):
    subprocess.run(["xdotool", "key", "--clearmodifiers", *keys], check=False)
    pump(0.6)


def pump(seconds):
    end = time.time() + seconds
    ctx = GLib.MainContext.default()
    while time.time() < end:
        while ctx.pending():
            ctx.iteration(False)
        time.sleep(0.02)


def on_event(ev):
    try:
        if ev.type.startswith("object:announcement"):
            text = ev.any_data if isinstance(ev.any_data, str) else str(ev.any_data)
            announcements.append(text)
        elif ev.type.startswith("object:state-changed:focused") and ev.detail1:
            src = ev.source
            focus_log.append((src.get_role_name(), src.get_name() or ""))
    except Exception as e:  # noqa: BLE001
        print("event error", e)


listener = Atspi.EventListener.new(on_event)
listener.register("object:announcement")
listener.register("object:state-changed:focused")


def find_app():
    for _ in range(100):
        desk = Atspi.get_desktop(0)
        for i in range(desk.get_child_count()):
            a = desk.get_child_at_index(i)
            if a and a.get_process_id() == int(os.environ["BBR_APP_PID"]):
                return a
        pump(0.2)
    return None


def walk(obj, depth=0, out=None):
    if out is None:
        out = []
    if obj is None or depth > 40:
        return out
    try:
        states = obj.get_state_set()
        if not states.contains(Atspi.StateType.SHOWING) and depth > 1:
            return out
        out.append(obj)
        role = obj.get_role()
        # Lists and tables: their rows are data, not controls; don't descend.
        if role in (Atspi.Role.TABLE, Atspi.Role.TREE_TABLE, Atspi.Role.TREE, Atspi.Role.LIST, Atspi.Role.MENU_BAR):
            return out
        for i in range(obj.get_child_count()):
            walk(obj.get_child_at_index(i), depth + 1, out)
    except Exception:  # noqa: BLE001
        pass
    return out


def every_object(obj, depth=0, out=None):
    """Everything under obj, on screen or scrolled out of view (screen readers get events from both)."""
    if out is None:
        out = []
    if obj is None or depth > 40:
        return out
    try:
        out.append(obj)
        if obj.get_role() in (Atspi.Role.TABLE, Atspi.Role.TREE_TABLE, Atspi.Role.TREE, Atspi.Role.MENU_BAR):
            return out
        for i in range(obj.get_child_count()):
            every_object(obj.get_child_at_index(i), depth + 1, out)
    except Exception:  # noqa: BLE001
        pass
    return out


def focusable_controls(root):
    res = []
    for o in walk(root):
        try:
            st = o.get_state_set()
            if st.contains(Atspi.StateType.FOCUSABLE) and st.contains(Atspi.StateType.SHOWING):
                res.append(o)
        except Exception:  # noqa: BLE001
            pass
    return res


def main():
    app = find_app()
    if not app:
        sys.exit("the app never appeared on the accessibility bus")
    print("app on the bus:", app.get_name(), flush=True)
    pump(3)
    # A warning about the sound output (none on the test display) may be open: close it.
    for i in range(app.get_child_count()):
        w = app.get_child_at_index(i)
        if w and w.get_role() in (Atspi.Role.ALERT, Atspi.Role.DIALOG):
            print("closing dialog:", w.get_name(), flush=True)
            key("Return")
    pages = [("ctrl+1", "Now Playing"), ("ctrl+2", "Favorites"), ("ctrl+3", "Recently Played"),
             ("ctrl+4", "Radio Sound"), ("ctrl+5", "Popular"), ("ctrl+6", "Near Me"), ("ctrl+7", "HD Radio"),
             ("ctrl+8", "Countries"), ("ctrl+9", "Genres"), ("ctrl+f", "Search"), ("ctrl+comma", "Settings")]
    win = None
    for i in range(app.get_child_count()):
        w = app.get_child_at_index(i)
        if w and w.get_role() == Atspi.Role.FRAME:
            win = w
    if not win:
        sys.exit("no main window")
    for k, title in pages:
        key(k)
        pump(2.5)
        name = win.get_name() or ""
        if title.split()[0] not in name:
            fail(f"{k}: window title is {name!r}, expected the {title} page")
        ctrls = focusable_controls(win)
        unnamed = [(c.get_role_name()) for c in ctrls if not (c.get_name() or "").strip()
                   and c.get_role() not in (Atspi.Role.TABLE_CELL, Atspi.Role.MENU_ITEM, Atspi.Role.PANEL,
                                            Atspi.Role.VIEWPORT, Atspi.Role.SCROLL_PANE, Atspi.Role.FRAME)]
        print(f"{title}: {len(ctrls)} focusable controls", flush=True)
        for c in ctrls:
            print(f"    {c.get_role_name()}: {c.get_name()!r}", flush=True)
        if unnamed:
            fail(f"{title}: controls without a name: {unnamed}")
        # Nothing a screen reader takes for a progress bar: Linda beeps at every change of one.
        bars = [o.get_role_name() for o in every_object(win) if o.get_role() in (Atspi.Role.PROGRESS_BAR, Atspi.Role.LEVEL_BAR)]
        if bars:
            fail(f"{title}: has {len(bars)} progress or level bars, which make Linda beep")
        # Tab through the page: record what gets the focus.
        focus_log.clear()
        for _ in range(min(40, len(ctrls) + 3)):
            key("Tab")
        reached = {n for (_, n) in focus_log}
        print(f"    Tab reached {len(reached)} named controls", flush=True)
        if len(focus_log) == 0:
            fail(f"{title}: Tab moved the focus nowhere")
    # Combo boxes: each has a label tied to it (labelled-by), which Linda and Orca read as its name, and Down
    # changes the choice while it is closed.
    key("ctrl+comma")
    pump(2)
    combos = [o for o in walk(win) if o.get_role() == Atspi.Role.COMBO_BOX]
    for c in combos:
        rels = [r for r in c.get_relation_set() if r.get_relation_type() == Atspi.RelationType.LABELLED_BY]
        label = rels[0].get_target(0).get_name() if rels else ""
        if not label:
            fail(f"Settings: combo box {c.get_name()!r} has no label tied to it")
    print("Settings combo boxes:", [(c.get_name()) for c in combos], flush=True)
    first = combos[0] if combos else None
    if first:
        before = first.get_name()
        key("ctrl+comma")
        pump(1)
        key("Down")
        pump(1)
        after = first.get_name()
        print(f"Down on the first combo box: {before!r} -> {after!r}", flush=True)
        if before == after:
            fail("Down did not change the combo box's choice")
        key("Up")
    # Settings, "Show sound meters": off removes the meters and the signal line from Now Playing, and is saved.
    def really_visible(o):
        # GTK 3 keeps "visible" on a widget inside a hidden box: every container above it must be visible too.
        while o is not None and o.get_role() != Atspi.Role.FRAME:
            if not o.get_state_set().contains(Atspi.StateType.VISIBLE):
                return False
            o = o.get_parent()
        return True

    def meter_parts():
        objs = every_object(win)
        sig = [o for o in objs if (o.get_name() or "").startswith("Signal:") and really_visible(o)]
        drawn = [o for o in objs if o.get_role() == Atspi.Role.REDUNDANT_OBJECT and really_visible(o)]
        return len(sig), len(drawn)

    key("ctrl+1")
    pump(2)
    print("meters shown (signal lines, drawn meters):", meter_parts(), flush=True)
    if meter_parts() == (0, 0):
        fail("Now Playing shows no sound meters while the setting is on")
    key("ctrl+comma")
    pump(2)
    box = [o for o in every_object(win) if o.get_role() == Atspi.Role.CHECK_BOX and o.get_name() == "Show sound meters"]
    if not box:
        fail("Settings has no 'Show sound meters' check box")
    else:
        if not box[0].get_state_set().contains(Atspi.StateType.CHECKED):
            fail("'Show sound meters' is not on by default")
        box[0].get_action_iface().do_action(0)
        pump(1)
        key("ctrl+1")
        pump(2)
        print("meters with the setting off:", meter_parts(), flush=True)
        if meter_parts() != (0, 0):
            fail("Now Playing still shows sound meters with 'Show sound meters' off")
        lib = open(os.path.join(os.environ["BBR_TEST_DIR"], "data", "Berry Burst Radio", "library.json")).read()
        if '"showMeters": false' not in lib.replace('":false', '": false'):
            fail("'Show sound meters' off was not saved")
        key("ctrl+comma")
        pump(2)
        box[0].get_action_iface().do_action(0)
        pump(1)
        key("ctrl+1")
        pump(2)
        print("meters with the setting on again:", meter_parts(), flush=True)
        if meter_parts() == (0, 0):
            fail("the sound meters did not come back")
    # F6 cycle from a list page (sidebar, page, player bar)
    key("ctrl+2")
    focus_log.clear()
    key("F6")
    key("F6")
    key("F6")
    print("F6 focus:", focus_log, flush=True)
    if len(focus_log) < 3:
        fail("F6 did not move the focus three times")
    # Announcement: What's Playing
    announcements.clear()
    key("ctrl+i")
    pump(1.5)
    print("announcements:", announcements, flush=True)
    if not announcements:
        fail("Ctrl+I (What's Playing) announced nothing")
    # Radio Sound: arrowing in Type of radio switches the radio and announces it once arrowing pauses.
    key("ctrl+4")
    pump(2)
    announcements.clear()
    focus_log.clear()
    key("Down")
    pump(2)
    print("radio list focus:", focus_log[-1:] if focus_log else None, "announced:", announcements, flush=True)
    if not any(a.startswith("Radio:") for a in announcements):
        fail("arrowing in the Type of radio list announced no radio")
    # Help opens and closes
    key("F1")
    pump(1.5)
    dialogs = [app.get_child_at_index(i) for i in range(app.get_child_count())]
    names = [d.get_name() for d in dialogs if d]
    print("windows after F1:", names, flush=True)
    if not any("Help" in (n or "") for n in names):
        fail("F1 did not open Help")
    key("Escape")
    print("RESULT:", "everything passed" if not failures else f"{len(failures)} failures", flush=True)
    return 1 if failures else 0


sys.exit(main())
