#!/usr/bin/env python3
"""xin.py type TEXT | key NAME | chord MOD KEY | move DX DY | click | abs X Y | sleep S  (on DISPLAY :7 via XTEST)"""
import sys, time
from Xlib import X, XK, display
from Xlib.ext import xtest
d = display.Display(__import__('os').environ.get('EMU_DISPLAY', ':7'))
def key(name, shift=False):
    kc = d.keysym_to_keycode(XK.string_to_keysym(name))
    sh = d.keysym_to_keycode(XK.string_to_keysym('Shift_L'))
    if shift: xtest.fake_input(d, X.KeyPress, sh); d.sync(); time.sleep(0.03)
    xtest.fake_input(d, X.KeyPress, kc); d.sync(); time.sleep(0.06)
    xtest.fake_input(d, X.KeyRelease, kc); d.sync(); time.sleep(0.03)
    if shift: xtest.fake_input(d, X.KeyRelease, sh); d.sync()
    time.sleep(0.05)
special = {' ':'space',':':'colon','/':'slash','.':'period','>':'greater','-':'minus','_':'underscore','\n':'Return','"':'quotedbl','=':'equal','*':'asterisk'}
shifted = set(':>_"*') | set('ABCDEFGHIJKLMNOPQRSTUVWXYZ')
a = sys.argv[1:]
while a:
    c = a.pop(0)
    if c == 'type':
        for ch in a.pop(0):
            name = special.get(ch, ch.lower() if ch.isalpha() else ch)
            key(name, ch in shifted)
    elif c == 'key':
        key(a.pop(0))
    elif c == 'move':
        dx, dy = int(a.pop(0)), int(a.pop(0))
        # relative motion in small steps
        steps = max(1, max(abs(dx), abs(dy)) // 20)
        for i in range(steps):
            xtest.fake_input(d, X.MotionNotify, True, x=dx//steps, y=dy//steps); d.sync(); time.sleep(0.02)
        rx, ry = dx - (dx//steps)*steps, dy - (dy//steps)*steps
        if rx or ry: xtest.fake_input(d, X.MotionNotify, True, x=rx, y=ry); d.sync()
    elif c == 'abs':
        xtest.fake_input(d, X.MotionNotify, False, x=int(a.pop(0)), y=int(a.pop(0))); d.sync()
    elif c == 'click':
        b = 1
        xtest.fake_input(d, X.ButtonPress, b); d.sync(); time.sleep(0.15)
        xtest.fake_input(d, X.ButtonRelease, b); d.sync(); time.sleep(0.1)
    elif c == 'down':
        xtest.fake_input(d, X.ButtonPress, 1); d.sync(); time.sleep(0.1)
    elif c == 'up':
        xtest.fake_input(d, X.ButtonRelease, 1); d.sync(); time.sleep(0.1)
    elif c == 'chord':
        m = d.keysym_to_keycode(XK.string_to_keysym(a.pop(0)))
        k = d.keysym_to_keycode(XK.string_to_keysym(a.pop(0)))
        for kc, press in ((m, 1), (k, 1), (k, 0), (m, 0)):
            xtest.fake_input(d, X.KeyPress if press else X.KeyRelease, kc); d.sync(); time.sleep(0.1)
    elif c == 'sleep':
        time.sleep(float(a.pop(0)))
