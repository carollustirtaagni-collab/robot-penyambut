#!/usr/bin/env python3
"""Robot penyambut media player (Jetson Nano, Python 3.6, GStreamer 1.14).

Loops MEDIA_DIR/idle.mp4. A line from the ESP32 over USB serial:
  PLAY <name>  -> switch at once to MEDIA_DIR/<name>.mp4, back to idle when it ends
  STOP         -> back to idle
Anything else (ESP32 boot log, noise) is ignored.

Env overrides: MEDIA_DIR, SERIAL_PORT, BAUD, VIDEO_SINK, AUDIO_SINK (gst-launch syntax).
Self-check: python3 penyambut.py --demo
"""
import os
import re
import sys
import threading
import time

import gi
gi.require_version("Gst", "1.0")
gi.require_version("GstVideo", "1.0")
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GdkX11", "3.0")
from gi.repository import Gdk, GdkX11, GLib, Gst, GstVideo, Gtk  # noqa: E402,F401  GdkX11 enables get_xid()

MEDIA_DIR = os.path.expanduser(os.environ.get("MEDIA_DIR", "~/media"))
SERIAL_PORT = os.environ.get("SERIAL_PORT", "/dev/ttyUSB0")
BAUD = int(os.environ.get("BAUD", "115200"))
# nvoverlaysink hangs on the 2nd clip in one process; nv3dsink doesn't. It draws into our fullscreen window.
VIDEO_SINK = os.environ.get("VIDEO_SINK", "nv3dsink")
AUDIO_SINK = os.environ.get("AUDIO_SINK", "autoaudiosink")  # e.g. "alsasink device=plughw:CARD=Device"
IDLE = "idle"
NAME = re.compile(r"[A-Za-z0-9_-]{1,64}")  # no dots/slashes: a name can't escape MEDIA_DIR


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def parse(line):
    """'PLAY 3' -> '3', 'STOP' -> IDLE, anything else -> None."""
    parts = line.strip().split()
    if len(parts) == 1 and parts[0].upper() == "STOP":
        return IDLE
    if len(parts) == 2 and parts[0].upper() == "PLAY" and NAME.fullmatch(parts[1]):
        return parts[1]
    return None


def split_lines(buf, chunk):
    """Append chunk to buf; return (complete lines, leftover). Drops runaway garbage."""
    *lines, rest = (buf + chunk).split(b"\n")
    return lines, (rest if len(rest) < 256 else b"")


def fullscreen_window():
    """Black borderless fullscreen window over Unity's panel/launcher, no cursor. Returns its X id."""
    css = Gtk.CssProvider()
    css.load_from_data(b"window { background: black; }")
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), css, Gtk.STYLE_PROVIDER_PRIORITY_USER)
    win = Gtk.Window(title="penyambut")
    win.connect("destroy", Gtk.main_quit)
    win.fullscreen()
    win.show_all()
    gdk_win = win.get_window()
    gdk_win.set_cursor(Gdk.Cursor.new_for_display(gdk_win.get_display(), Gdk.CursorType.BLANK_CURSOR))
    return gdk_win.get_xid()


class Player:
    def __init__(self, xid):
        self.pb = Gst.ElementFactory.make("playbin")
        self.pb.set_property("video-sink", Gst.parse_bin_from_description(VIDEO_SINK, True))
        self.pb.set_property("audio-sink", Gst.parse_bin_from_description(AUDIO_SINK, True))
        bus = self.pb.get_bus()
        bus.add_signal_watch()
        bus.connect("message::eos", self.on_eos)
        bus.connect("message::error", self.on_error)
        bus.enable_sync_message_emission()
        bus.connect("sync-message::element", self.on_sync, xid)
        self.current = None
        self.retry = None

    def play(self, name):
        path = os.path.join(MEDIA_DIR, name + ".mp4")
        if not os.path.isfile(path):
            log("file tidak ada: " + path)
            return False
        self.retry = None
        self.pb.set_state(Gst.State.READY)
        self.pb.set_property("uri", Gst.filename_to_uri(path))
        self.pb.set_state(Gst.State.PLAYING)
        self.current = name
        log("play " + name)
        return False  # one-shot when used as a GLib callback

    @staticmethod
    def on_sync(_bus, msg, xid):
        if GstVideo.is_video_overlay_prepare_window_handle_message(msg):
            msg.src.set_window_handle(xid)

    def on_eos(self, _bus, _msg):
        # Restart instead of seek-to-0: with nvv4l2decoder the seek after EOS only worked once, then idle froze.
        if self.current == IDLE:
            log("loop idle")
        self.play(IDLE)

    def on_error(self, _bus, msg):
        err, _dbg = msg.parse_error()
        log("error %s: %s" % (self.current, err.message))
        if self.retry is None:  # one failure posts several errors; recover once
            # a broken idle file would spin; wait before retrying it
            self.retry = GLib.timeout_add_seconds(3 if self.current == IDLE else 0, self.play, IDLE)


def read_serial(on_name):
    import serial
    last_err = None
    while True:
        try:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = SERIAL_PORT, BAUD, 1
            s.dtr = s.rts = False  # don't pulse the DevKit's auto-reset (EN/IO0) on open
            s.open()
            log("serial terbuka: " + SERIAL_PORT)
            last_err, buf = None, b""
            with s:
                while True:
                    lines, buf = split_lines(buf, s.read(s.in_waiting or 1))
                    for line in lines:
                        name = parse(line.decode("ascii", "ignore"))
                        if name:
                            GLib.idle_add(on_name, name)
        except (OSError, serial.SerialException) as e:
            if str(e) != last_err:  # ESP32 unplugged for hours shouldn't flood the log
                log("serial: %s (coba lagi tiap 2 dtk)" % e)
                last_err = str(e)
            time.sleep(2)


def main():
    Gst.init(None)
    Gtk.init(None)
    player = Player(fullscreen_window())
    player.play(IDLE)
    threading.Thread(target=read_serial, args=(player.play,), daemon=True).start()
    Gtk.main()


def demo():
    assert parse("PLAY 3\r\n") == "3"
    assert parse("play sambut") == "sambut"
    assert parse("STOP") == IDLE
    for bad in ["", "PLAY", "PLAY ../x", "PLAY a.mp4", "PLAY 1 2", "ets Jun  8 2016 rst:0x1", "PLAY " + "a" * 65]:
        assert parse(bad) is None, bad
    lines, rest = split_lines(b"PL", b"AY 1\nSTO")
    assert lines == [b"PLAY 1"] and rest == b"STO"
    assert split_lines(b"", b"x" * 300) == ([], b"")
    print("demo OK")


if __name__ == "__main__":
    demo() if sys.argv[1:] == ["--demo"] else main()
