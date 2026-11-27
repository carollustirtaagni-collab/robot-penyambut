#!/usr/bin/env python3
"""Robot penyambut media player (Jetson Nano, Python 3.6, GStreamer 1.14).

A silent video loops fullscreen (MEDIA_DIR/idle.mp4 at start). Sounds play on top of it.
Lines from the ESP32 over USB serial:
  PLAY <name>   -> play sound MEDIA_DIR/suara/<name>.(wav|mp3|ogg); the video keeps looping
  VIDEO <name>  -> loop MEDIA_DIR/<name>.mp4 instead (a running sound keeps playing)
  STOP          -> stop the sound (not a mute) and loop idle.mp4 (failsafe)
Anything else (ESP32 boot log, '#' debug lines, noise) is ignored.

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
SOUND_DIR = os.path.join(MEDIA_DIR, "suara")
SOUND_EXT = ("wav", "mp3", "ogg")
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
    """'PLAY 3' -> ('sound', '3'), 'VIDEO loop2' -> ('video', 'loop2'), 'STOP' -> ('stop', IDLE), else None."""
    parts = line.strip().split()
    if len(parts) == 1 and parts[0].upper() == "STOP":
        return ("stop", IDLE)
    if len(parts) == 2 and NAME.fullmatch(parts[1]):
        kind = {"PLAY": "sound", "VIDEO": "video"}.get(parts[0].upper())
        if kind:
            return (kind, parts[1])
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


def playbin(video_sink, audio_sink):
    pb = Gst.ElementFactory.make("playbin")
    pb.set_property("video-sink", Gst.parse_bin_from_description(video_sink, True))
    pb.set_property("audio-sink", Gst.parse_bin_from_description(audio_sink, True))
    return pb


def start(pb, path):
    pb.set_state(Gst.State.READY)
    pb.set_property("uri", Gst.filename_to_uri(path))
    pb.set_state(Gst.State.PLAYING)


class Player:
    def __init__(self, xid):
        self.video = playbin(VIDEO_SINK, "fakesink sync=true")  # videos are silent: drop their own audio
        self.sound = playbin("fakesink", AUDIO_SINK)  # mp3 cover art must not open a second video window
        bus = self.video.get_bus()
        bus.add_signal_watch()
        bus.connect("message::eos", lambda *_: self.play_video(self.current))  # restart: seek after EOS froze
        bus.connect("message::error", self.on_video_error)
        bus.enable_sync_message_emission()
        bus.connect("sync-message::element", self.on_sync, xid)
        bus = self.sound.get_bus()
        bus.add_signal_watch()
        bus.connect("message::eos", lambda *_: self.sound.set_state(Gst.State.NULL))
        bus.connect("message::error", self.on_sound_error)
        self.current = None
        self.retry = None

    def command(self, cmd):
        kind, name = cmd
        if kind == "sound":
            self.play_sound(name)
            return False
        if kind == "stop":  # R3: end the sound itself; the output stays unmuted for the next one
            self.sound.set_state(Gst.State.NULL)
        self.play_video(name)  # VIDEO (L3) lets a running sound keep playing
        return False  # one-shot GLib callback

    def play_video(self, name):
        path = os.path.join(MEDIA_DIR, name + ".mp4")
        if not os.path.isfile(path):
            log("file tidak ada: " + path)
            return False
        self.retry = None
        start(self.video, path)
        if name != self.current:  # don't log every loop
            log("video " + name)
        self.current = name
        return False

    def play_sound(self, name):
        for ext in SOUND_EXT:
            path = os.path.join(SOUND_DIR, name + "." + ext)
            if os.path.isfile(path):
                start(self.sound, path)  # a new button cuts the previous sound off
                log("suara " + name)
                return
        log("suara tidak ada: %s/%s.(%s)" % (SOUND_DIR, name, "|".join(SOUND_EXT)))

    @staticmethod
    def on_sync(_bus, msg, xid):
        if GstVideo.is_video_overlay_prepare_window_handle_message(msg):
            msg.src.set_window_handle(xid)

    def on_video_error(self, _bus, msg):
        log("error video %s: %s" % (self.current, msg.parse_error()[0].message))
        if self.retry is None:  # one failure posts several errors; recover once
            # a broken idle file would spin; wait before retrying it
            self.retry = GLib.timeout_add_seconds(3 if self.current == IDLE else 0, self.play_video, IDLE)

    def on_sound_error(self, _bus, msg):
        log("error suara: " + msg.parse_error()[0].message)
        self.sound.set_state(Gst.State.NULL)


def read_serial(on_cmd):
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
                        cmd = parse(line.decode("ascii", "ignore"))
                        if cmd:
                            GLib.idle_add(on_cmd, cmd)
        except (OSError, serial.SerialException) as e:
            if str(e) != last_err:  # ESP32 unplugged for hours shouldn't flood the log
                log("serial: %s (coba lagi tiap 2 dtk)" % e)
                last_err = str(e)
            time.sleep(2)


def main():
    Gst.init(None)
    Gtk.init(None)
    player = Player(fullscreen_window())
    player.play_video(IDLE)
    threading.Thread(target=read_serial, args=(player.command,), daemon=True).start()
    Gtk.main()


def demo():
    assert parse("PLAY 3\r\n") == ("sound", "3")
    assert parse("play sambut") == ("sound", "sambut")
    assert parse("VIDEO loop2") == ("video", "loop2")
    assert parse("STOP") == ("stop", IDLE)
    for bad in ["", "PLAY", "PLAY ../x", "PLAY a.mp4", "PLAY 1 2", "VIDEO", "SHOW 1", "# PLAY 1",
                "ets Jun  8 2016 rst:0x1", "PLAY " + "a" * 65]:
        assert parse(bad) is None, bad
    lines, rest = split_lines(b"PL", b"AY 1\nSTO")
    assert lines == [b"PLAY 1"] and rest == b"STO"
    assert split_lines(b"", b"x" * 300) == ([], b"")
    print("demo OK")


if __name__ == "__main__":
    demo() if sys.argv[1:] == ["--demo"] else main()
