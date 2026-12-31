"""Shows Claude Live View with made-up sessions, so nothing of your own is on screen.

    python demo/demo.py                    opens the window
    python demo/demo.py --shot out.png     saves a picture instead (all options of the program work)

It writes a small pretend ".claude" folder and a pretend project into obj/demo.
Only the Python standard library is needed.
"""
import json, math, os, random, struct, subprocess, sys, threading, time, wave, zlib
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / "obj" / "demo"
WORK = BASE / "work"
CLAUDE = BASE / "claude"
random.seed(4)


def png(path, w, h, f):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw += bytes(max(0, min(255, int(c))) for c in f(x, y))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + part(b"IDAT", zlib.compress(bytes(raw), 6)) + part(b"IEND", b""))


def mix(a, b, t):
    return tuple(p + (q - p) * t for p, q in zip(a, b))


def hills(sky, low, sun, tones):
    def f(x, y):
        c = mix(sky, low, y / 270)
        if math.hypot(x - 350, y - 80) < 30:
            c = sun
        for i, tone in enumerate(tones):
            if y > 130 + i * 40 + 22 * math.sin(x / (52 - i * 9) + i * 2):
                c = tone
        return c
    return f


def chart(x, y):
    n = (x - 30) // 62
    if 0 <= n < 7 and 30 + n * 62 + 40 > x:
        top = 220 - (70, 96, 120, 150, 132, 104, 84)[n]
        if top < y < 220:
            return mix((255, 178, 64), (236, 84, 96), (y - top) / 160)
    return (70, 78, 98) if y in (100, 160, 220) else (28, 32, 44)


def rocket(path):
    v, f = [], []
    n, rings = 28, [(0.62, -1.5), (0.55, -1.3), (0.66, -0.6), (0.66, 0.5), (0.48, 1.2), (0.24, 1.75), (0.01, 2.05)]
    for r, y in rings:
        for i in range(n):
            a = 2 * math.pi * i / n
            v.append((r * math.cos(a), y, r * math.sin(a)))
    for k in range(len(rings) - 1):
        for i in range(n):
            a, b = k * n + i + 1, k * n + (i + 1) % n + 1
            f.append((a, a + n, b + n, b))
    for i in range(4):
        a = math.pi / 2 * i + 0.4
        c, s, m = math.cos(a), math.sin(a), len(v)
        for w in (-0.05, 0.05):
            for r, y in ((0.6, -0.5), (1.25, -1.5), (1.25, -1.9), (0.6, -1.35)):
                v.append((r * c - w * s, y, r * s + w * c))
        f += [(m + 1, m + 2, m + 3, m + 4), (m + 8, m + 7, m + 6, m + 5)]
        f += [(m + 1 + j, m + 5 + j, m + 5 + (j + 1) % 4, m + 1 + (j + 1) % 4) for j in range(4)]
    path.write_text("".join("v %.4f %.4f %.4f\n" % p for p in v) + "".join("f " + " ".join(map(str, q)) + "\n" for q in f))


def chime(path):
    rate, out = 22050, bytearray()
    for i in range(rate * 2):
        t = i / rate
        s = sum(math.sin(2 * math.pi * hz * (t - at)) * math.exp(-4 * (t - at)) for at, hz in ((0, 523), (0.25, 659), (0.5, 784)) if t >= at)
        out += struct.pack("<h", int(8000 * s))
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(bytes(out))


class Session:
    def __init__(self, name, status, folder, start):
        self.id = "%08x-0000-4000-8000-%012x" % (random.getrandbits(32), random.getrandbits(48))
        self.dir, self.n, self.t = WORK / folder, 0, time.time() - start * 60
        self.dir.mkdir(parents=True, exist_ok=True)
        (CLAUDE / "projects" / folder).mkdir(parents=True, exist_ok=True)
        (CLAUDE / "sessions").mkdir(exist_ok=True)
        self.file = CLAUDE / "projects" / folder / (self.id + ".jsonl")
        self.file.write_text("")
        (CLAUDE / "sessions" / (self.id[:8] + ".json")).write_text(json.dumps(
            {"pid": os.getpid(), "sessionId": self.id, "name": name, "cwd": str(self.dir), "status": status, "statusUpdatedAt": int(time.time() * 1000) - 90000}))
        self.row("user", {"role": "user", "content": "Please go on with " + name.lower()})

    def row(self, kind, message, **more):
        at = datetime.fromtimestamp(self.t, timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
        with open(self.file, "a", encoding="utf8") as f:
            f.write(json.dumps({"type": kind, "message": message, "timestamp": at, "cwd": str(self.dir), "sessionId": self.id, **more}, separators=(",", ":")) + "\n")

    def tool(self, name, args, out="", took=6, done=True):
        self.n += 1
        i = "toolu_%s_%d" % (self.id[:8], self.n)
        self.row("assistant", {"role": "assistant", "stop_reason": "tool_use", "content": [{"type": "tool_use", "id": i, "name": name, "input": args}]})
        self.t += took
        if done:
            self.row("user", {"role": "user", "content": [{"type": "tool_result", "tool_use_id": i, "content": out}]},
                     toolUseResult={"stdout": out, "stderr": ""} if name == "Bash" else {})
            self.t += 9

    def background(self, words, command):
        """A command that goes on by itself."""
        self.tool("Bash", {"command": command, "description": words}, took=0, done=False)
        self.row("user", {"role": "user", "content": [{"type": "tool_result", "tool_use_id": "toolu_%s_%d" % (self.id[:8], self.n), "content": "It runs in the background."}]},
                 toolUseResult={"stdout": "", "stderr": "", "backgroundTaskId": "job%d" % self.n})
        self.t += 5

    def helper(self, words, tool, args):
        """A helper agent of this session, busy with one thing."""
        main, self.n = self.file, self.n + 1
        self.file = main.with_suffix("") / "subagents" / ("agent-%d.jsonl" % self.n)
        self.file.parent.mkdir(parents=True, exist_ok=True)
        self.file.write_text("")
        self.row("user", {"role": "user", "content": words})
        self.tool(tool, args, took=0, done=False)
        self.file = main

    def say(self, text):
        self.row("assistant", {"role": "assistant", "stop_reason": "end_turn", "content": [{"type": "text", "text": text}]})

    def edit(self, file, old, new):
        self.tool("Edit", {"file_path": str(self.dir / file), "old_string": old, "new_string": new}, "The file was changed.")

    def write(self, file, text):
        self.tool("Write", {"file_path": str(self.dir / file), "content": text}, "The file was made.")

    def run(self, words, command, out, **k):
        self.tool("Bash", {"command": command, "description": words}, out, **k)

    def send(self, *files, words=""):
        for n, f in enumerate(files):
            os.utime(self.dir / f, (self.t + n, self.t + n))
        self.tool("SendUserFile", {"files": [str(self.dir / f) for f in files], "caption": words}, "Sent.")


def build():
    w = Session("Weather app: week page", "busy", "weather-app", 24)
    png(w.dir / "week.png", 480, 270, chart)
    w.write("src/week.ts", "import { Day } from './day';\n\n// The warmest day of the week, for the headline\nexport function warmest(days: Day[]): Day {\n  return days.reduce((a, b) => (b.high > a.high ? b : a));\n}\n\nexport function average(days: Day[]): number {\n  const sum = days.reduce((n, d) => n + d.high, 0);\n  return Math.round(sum / days.length);\n}\n")
    w.run("Run the tests", "npm test", "PASS  src/week.test.ts\n  warmest: picks the highest day\n  average: rounds to whole degrees\n\nTests: 14 passed, 14 total")
    w.edit("src/day.ts", "  const label = date.toDateString();\n  return { label, high, low };", "  const label = date.toLocaleDateString(locale, { weekday: 'long' });\n  const rain = Math.round(chance * 100);\n  return { label, high, low, rain };")
    w.send("week.png", words="The week page with warm colours for warm days.")
    w.edit("src/chart.ts", "const top = 220 - day.high * 4;\nctx.fillStyle = 'orange';\nctx.fillRect(x, top, 40, 220 - top);", "const top = 220 - day.high * scale;\nconst warm = ctx.createLinearGradient(0, top, 0, 220);\nwarm.addColorStop(0, '#ffb240');\nwarm.addColorStop(1, '#ec5460');\nctx.fillStyle = warm;\nctx.fillRect(x, top, 40, 220 - top);")
    w.t = time.time() - 30
    w.background("Phone simulator", "npm run simulator")
    w.helper("Check the colours", "Grep", {"pattern": "orange"})
    w.helper("Read about rain charts", "WebSearch", {"query": "rain chart examples"})
    w.t = time.time() - 12
    w.run("Building the app for the phone", "npm run build", "", took=0, done=False)

    g = Session("Space garden: first level", "busy", "space-garden", 40)
    png(g.dir / "morning.png", 480, 270, hills((96, 176, 236), (232, 244, 250), (255, 236, 150), [(116, 190, 130), (72, 156, 104), (44, 116, 84)]))
    png(g.dir / "evening.png", 480, 270, hills((58, 42, 104), (250, 150, 110), (255, 220, 160), [(150, 84, 120), (102, 58, 104), (58, 36, 76)]))
    rocket(g.dir / "rocket.obj")
    chime(g.dir / "gate_opens.wav")
    g.write("scripts/seed.gd", "extends Node2D\n\nvar age := 0.0\n\nfunc _process(delta):\n    age += delta\n    scale = Vector2.ONE * min(1.0, age / 3.0)\n    if age > 3.0:\n        bloom()\n")
    g.run("Make the rocket model", "python tools/rocket.py", "Saved rocket.obj")
    g.send("rocket.obj", words="The rocket for the end of the level.")
    g.edit("scripts/player.gd", "    velocity.y += 980 * delta\n    if Input.is_action_just_pressed(\"jump\"):\n        velocity.y = -420", "    velocity.y += GRAVITY * delta\n    if is_on_floor():\n        late = 0.1\n    late -= delta\n    if Input.is_action_just_pressed(\"jump\") and late > 0:\n        velocity.y = JUMP")
    g.send("gate_opens.wav", "morning.png", "evening.png", words="Morning and evening, and the sound of the gate.")
    lighthouse(g)
    g.t = time.time() - 40
    g.tool("Read", {"file_path": str(g.dir / "evening.png")}, "picture", took=2)

    r = Session("Recipe book: print layout", "idle", "recipe-book", 70)
    r.write("print.css", "@page { margin: 18mm; }\n\n.recipe { break-inside: avoid; }\n.recipe h2 { font-size: 20pt; }\n.steps li { margin-bottom: 4mm; }\n")
    r.run("Make the PDF", "python make_book.py", "42 recipes, 58 pages\nSaved book.pdf")
    r.tool("mcp__app__wrap_up", {"recap": "The book prints on 58 pages with no recipe cut in half.", "ask": "Which cover should it get?"}, "ok")
    r.say("The book is ready.")
    return w, g


def lighthouse(s):
    """The same calls Claude makes with the drawing tools."""
    box = lambda x, y, z, w, h, d, c, **k: {"type": "box", "x": x, "y": y, "z": z, "w": w, "h": h, "d": d, "color": c, **k}
    s.tool("mcp__live-view__build", {"title": "Lighthouse", "clear": True, "parts": [
        {"type": "cylinder", "x": 0, "y": -0.3, "z": 0, "w": 9, "h": 0.6, "color": "#4f8f4a"},
        {"type": "sphere", "x": 2.6, "y": 0, "z": 1.8, "w": 1.8, "h": 1.1, "color": "#8c8f98"},
        {"type": "sphere", "x": -2.9, "y": 0, "z": 1.2, "w": 1.4, "h": 0.9, "color": "#7c7f88"}]}, "Built: 3 pieces.", took=1)
    s.tool("mcp__live-view__build", {"parts": [
        {"type": "cylinder", "x": 0, "y": 0.6 + i * 1.2, "z": 0, "w": 2.6 - i * 0.22, "h": 1.2, "color": ("#f2efe8", "#c8413b")[i % 2]} for i in range(5)]}, "Built: 5 pieces.", took=1)
    s.tool("mcp__live-view__build", {"parts": [
        {"type": "cylinder", "x": 0, "y": 6.1, "z": 0, "w": 2.3, "h": 0.2, "color": "#3b3f4a"},
        {"type": "cylinder", "x": 0, "y": 6.7, "z": 0, "w": 1.1, "h": 1.0, "color": "#ffd75e"},
        {"type": "cone", "x": 0, "y": 7.7, "z": 0, "w": 1.8, "h": 1.0, "color": "#c8413b"},
        box(0, 0.55, 1.3, 0.7, 1.1, 0.2, "#5a3b28"),
        box(-2.6, 0.7, -1.6, 2.0, 1.4, 1.6, "#e8dcc4", turn=25), box(-2.6, 1.5, -1.6, 2.3, 0.25, 1.9, "#8b4a3a", turn=25)]}, "Built: 6 pieces.", took=1)


def live(w, g):
    """New steps every few seconds, as if somebody is working."""
    for i in range(1, 200):
        time.sleep(5)
        w.t = g.t = time.time()
        if i % 6 == 0:
            lighthouse(g)
        else:
            w.write("src/part%d.ts" % i, "// Rain for hour %d to %d\n" % (i, i + 1) + "".join(
                "export function hour%d(chance: number, wind: number): string {\n  const drops = Math.round(chance * %d);\n  return wind > %d ? 'storm' : drops + ' mm';\n}\n\n" % (i * 10 + k, k + 4, 30 + k) for k in range(4)))


if __name__ == "__main__":
    BASE.mkdir(parents=True, exist_ok=True)
    for old in CLAUDE.rglob("*.json*"):
        old.unlink()
    w, g = build()
    if "--shot" not in sys.argv:
        threading.Thread(target=live, args=(w, g), daemon=True).start()
    sys.exit(subprocess.call([str(ROOT / "ClaudeLiveView.exe"), "--claude", str(CLAUDE), *sys.argv[1:]]))
