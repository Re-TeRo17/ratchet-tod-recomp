#!/usr/bin/env python3
"""The Options page script (lua/optHandler.lua) against a small model of the page written from docs/OPTIONS_PAGE_SPEC.md:
random key presses, and after each one everything the player sees (texts, colours' opacity, bars, highlight, help, title)
must be what the model says.   python -I tools/menu/test_options_page.py [script.lua]"""
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import lua50c  # noqa: E402
import opt_env  # noqa: E402

STOCK = [("0", "1", "get_sound_vol"), ("2", "3", "get_music_vol"), ("4", "5", "get_voice_vol"),
         ("8", "9", "is_help_text_on", "22", "23"), ("10", "11", "is_subtitles_on", "22", "23"),
         ("20", "21", "get_surround_on", "26", "27")]
SECTION_TEXT = {1: 160, 2: 161, 4: 166}
TITLE = {1: 167, 2: 164, 3: 165, 4: 166}
SLOTS = 6


def load_chars():
    inc = open(os.path.join(HERE, "..", "..", "src", "ui", "tod_menu_chars.inc"), encoding="utf8").read()
    return inc.split('"')[1]


CHARS = load_chars()


def lua_text(s):
    return s.encode("utf8").decode("latin1")      # the offline VM keeps byte strings as latin1


class Host:
    """The C++ side: rows with a section, a value and its texts."""
    def __init__(self, sections, page=0, last=False, titles=True):
        self.sections, self.page, self.last = sections, page, last
        self.values = [i % 3 for i in range(len(sections))]
        self.text = {141: " NOW.", 142: " LATER.", 159: "SECTION:", 160: "GAME", 161: "GRAPHICS", 163: "CHANGE IT.",
                     166: "REMASTERED"}
        if titles:
            self.text.update({164: "GRAPHICS OPTIONS", 165: "CHEAT", 167: "GAME OPTIONS"})
        for r in range(1, len(sections) + 1):
            self.text[1000 + r] = "ROW %d \u00d6\u00e0" % r
            self.text[2000 + r] = "HELP %d" % r
            for v in range(3):
                self.text[3000 + 10 * r + v] = "V%d-%d" % (r, v)
        self.calls = []
        self.decoded = 0

    def tail(self, r):
        return 0 if self.sections[r - 1] == 3 else 141 + r % 2

    def __call__(self, a):
        if not a:
            return [7071.0]
        op, r, v = int(a[0]), int(a[1]), int(a[2])
        self.calls.append((op, r, v))
        if op == 7:
            self.decoded += 1
            t = self.text.get(r, "")
            return [float(CHARS.index(t[v - 1]) + 1) if 1 <= v <= len(t) else 0.0]
        if op == 2:
            self.values[r - 1] = max(0, min(2, self.values[r - 1] + v))
        if op == 23:
            p, self.page = self.page, 0
            return [float(p)]
        return [float({0: len(self.sections), 1: 3000 + 10 * r + self.values[r - 1] if r else 0, 2: 1, 3: 1000 + r,
                       4: 2000 + r, 5: self.last, 6: self.tail(r) if r else 0, 10: 0,
                       11: self.sections[r - 1] if r else 1}[op])]


class Model:
    def __init__(self, host, state):
        self.host, self.state, self.sel, self.top = host, state, 1, 0

    def activate(self, page):
        self.title = None
        self.own = self.host is not None and page not in (1, 2, 3, 4)
        self.sec = page if page in (1, 2, 3, 4) else 1
        self.build()
        if not 1 <= self.sel <= len(self.rows):
            self.sel = 1
        if self.host and self.host.last:
            self.sel = len(self.rows)
        self.window()

    def build(self):
        self.rows = [("section",)] if self.own else []
        if self.sec == 1:
            self.rows += [("stock", i) for i in range(6)]
        if self.host:
            self.rows += [("host", r + 1) for r, s in enumerate(self.host.sections) if s == self.sec]

    def window(self):
        self.top = max(0, min(self.top, len(self.rows) - SLOTS))
        self.top = min(self.top, self.sel - 1)
        self.top = max(self.top, self.sel - SLOTS)

    def move(self, d):
        self.sel = (self.sel - 1 + d) % len(self.rows) + 1
        self.window()

    def change(self, d):
        row = self.rows[self.sel - 1]
        if row[0] == "section":
            order = [s for s in (1, 2, 4) if s == 1 or s in self.host.sections]
            self.sec = order[(order.index(self.sec) + d) % len(order)]
            self.top = 0
            self.build()

    def shown(self, row):
        """label, value, bar"""
        if row[0] == "section":
            return "SECTION:", self.host.text[SECTION_TEXT[self.sec]], None
        if row[0] == "host":
            return lua_text(self.host.text[1000 + row[1]]), self.host.text[3000 + 10 * row[1] + self.host.values[row[1] - 1]], None
        s = STOCK[row[1]]
        v = self.state[s[2]]
        return (s[0], "", v) if len(s) == 3 else (s[0], s[3] if v else s[4], None)

    def help(self, row):
        if row[0] == "section":
            return "CHANGE IT."
        if row[0] == "stock":
            return STOCK[row[1]][1]
        return self.host.text[2000 + row[1]] + self.host.text.get(self.host.tail(row[1]), "")


def seen(trace):
    """last write of everything on screen"""
    s = {}
    for t in trace:
        if t[0] == "text":
            s[t[1]] = t[2][:-2] if t[2].endswith(".0") else t[2]
        elif t[0] == "set":
            s[t[1] + "." + t[2]] = t[3]
        elif t[0] == "call" and t[1] == "highlight.position:set":
            s["highlight"] = t[2]
    return s


def check(env, m, what):
    s = seen(env.trace)
    for k in range(1, SLOTS + 1):
        i = m.top + k
        n = "row%d." % k
        lab, val, bar = m.shown(m.rows[i - 1]) if i <= len(m.rows) else ("", "", None)
        got = (s.get(n + "optLabel", ""), s.get(n + "optValue", ""))
        assert got == (lab, val), (what, k, got, (lab, val))
        assert s.get(n + "bar.opacity", 0.0) == (0.0 if bar is None else 100.0), (what, k, "bar")
        if bar is not None:
            assert abs(s[n + "bar.value.scale.x"] - 2 * bar) < 1e-6, (what, k, "fill")
            assert abs(s[n + "bar.value.position.x"] - (bar - 1) * 100) < 1e-6, (what, k, "fill position")
        if i <= len(m.rows):
            assert s[n + "optLabel.opacity"] == (100.0 if i == m.sel else 60.0), (what, k, "opacity")
    assert s["highlight"] == (100.0, 50.0 * (m.sel - m.top), 7.0), (what, s["highlight"])
    assert s["desc"] == m.help(m.rows[m.sel - 1]), (what, s["desc"])
    if m.host and 167 in m.host.text:
        m.title = m.host.text[TITLE[m.sec]]       # without text 167 the title is never touched
    assert s.get("Page_name2") == m.title, (what, s.get("Page_name2"), m.title)


def play(proto, rng, sections, bridge="host", titles=True, keys=120):
    env = opt_env.Env()
    host = Host(sections, titles=titles) if bridge == "host" else None

    def stock_native(a):
        if a:
            raise opt_env.LuaError("bad argument")
        return [True]
    if bridge != "nil":
        env.vm.g.set("is_rumble_on", host or stock_native)
    env.load(proto)
    env.method("onInitialize")
    assert not host or host.decoded == 0, "texts read while the page loads"
    m = Model(host, env.state)
    for visit in range(4):
        page = rng.choice([0, 0, 1, 2, 3, 4]) if host else 0
        if page > 1 and page not in sections:
            page = 0
        if host:
            host.page, host.last, host.calls = page, visit == 3, []
        env.trace.clear()
        env.method("onActivate")
        m.activate(page)
        check(env, m, "open page %d" % page)
        if host:
            ops = [c[0] for c in host.calls]
            assert ops.count(23) == 1 and ops.count(5) == 1, "ops 23 and 5 once per opening"
            assert 1 not in ops or ops.index(5) < ops.index(1), "values read before op 5"
        for _ in range(keys):
            key = rng.choice(["onDown", "onDown", "onUp", "onLeft", "onRight"])
            row, before = m.rows[m.sel - 1], dict(env.state)
            n = len(host.calls) if host else 0
            fx = len(env.trace)
            env.method(key)
            effects = [t[1:] for t in env.trace[fx:] if t[0] == "effect"]
            if key in ("onDown", "onUp"):
                m.move(1 if key == "onDown" else -1)
                assert effects == [("EVENT_GAINED_FOCUS", "CLASS_HIGHLIGHT_BOX")], (key, effects)
            else:
                d = 1 if key == "onRight" else -1
                want = ("EVENT_SUCCESS", "CLASS_BUTTON")
                if row[0] == "stock":
                    g = STOCK[row[1]][2]
                    if row[1] < 3:
                        edge = before[g] >= 1 if d > 0 else before[g] <= 0
                        want = ("EVENT_FAILED", "CLASS_HIGHLIGHT_BOX") if edge else want
                        assert abs(env.state[g] - max(0, min(1, before[g] + d / 10))) < 1e-3, (g, before[g], env.state[g])
                    else:
                        assert env.state[g] == (not before[g]), g
                m.change(d)
                steps = [c for c in host.calls[n:] if c[0] == 2] if host else []
                assert steps == ([(2, row[1], d)] if row[0] == "host" else []), (row, steps)
                assert effects == [want], (key, row, effects)
            check(env, m, key)
        n = len(host.calls) if host else 0
        env.method("onBack")
        assert env.trace[-1] == ("call", "goToSlide", 1.0), env.trace[-1]
        assert not host or host.calls[n:] == [(10, 0, 0)], "op 10 on the way out"


def main(argv):
    path = argv[0] if argv else os.path.join(HERE, "lua", "optHandler.lua")
    proto = lua50c.compile_chunk(open(path, encoding="latin1").read(), "optHandler")
    rng = random.Random(49)
    many = [1] * 23 + [2] * 15 + [3] * 5 + [4] * 25
    for sections in ([], [1], [1, 2, 2], [2, 4], [3, 1, 4, 2, 1, 2, 4, 1, 1], many):
        for titles in (True, False):
            play(proto, rng, sections, titles=titles)
    play(proto, rng, [], bridge="native")
    play(proto, rng, [], bridge="nil")
    print("options page OK")


if __name__ == "__main__":
    main(sys.argv[1:])
