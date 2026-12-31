# Claude Live View

A small Windows program that shows what [Claude Code](https://claude.com/claude-code) is doing right now, and what it is making.
It only reads. It never changes a file and never steers a session.

![Overview](docs/overview.png)

*The pictures on this page show made-up projects.*

## What you see

- **Left:** every session in every project, with one plain sentence about what it is doing, and whether it waits for you.
- **Overview:** the same sessions as cards, with the project, the helpers and the commands that run in the background. Click one to follow it.
- **Code:** what is written and changed, newest on top. Red lines went out, green lines came in.
  New code is written out letter by letter. Click "Live writing" to switch that off.
- **Commands:** what each command is for in plain words, and its latest output. Click one to see the exact command.
- **Things made:** pictures, 3D models, clips and sounds. Click one to see it large, turn it or play it.
- **Drawing:** what Claude draws and builds with the tools below, piece by piece. 3D models can be turned.
- **Today:** the day as a simple list.

![Code page](docs/code.png)

![Drawing](docs/drawing.png)

![Things made](docs/made.png)

## Start it

Double-click `ClaudeLiveView.exe`. Nothing has to be installed.
To put it on the desktop and in the Start menu, run this once in the program's folder:

```powershell
powershell -ExecutionPolicy Bypass -File pin.ps1
```

Windows does not let a program pin itself to the taskbar. Right-click its icon there and choose "Pin to taskbar".

| Key | What it does |
| --- | --- |
| 1 to 6 | Go to a page |
| Wheel, arrows, Page Up, Page Down, Home | Scroll |
| Ctrl and + or - or 0 | Larger, smaller or normal text |
| Left, Right | Next thing in the large view |
| Space | Play or pause |
| Esc | Close the large view |

## Let Claude draw and build live (MCP)

`live-view-mcp.exe` gives Claude two tools: `draw` for flat drawings and `build` for 3D models made of boxes, balls, cylinders and cones.
Connect it once, with the real path to the file:

```powershell
claude mcp add --scope user live-view -- "C:\path\to\live-view-mcp.exe"
```

New sessions then have the tools. Ask for example: "Use live-view to draw a house, a few shapes at a time." Then watch the Drawing page.
Each session starts its own small copy of the tool server (0.7 MB of its own memory when measured). It only checks the drawing and answers. It opens no files and no connections. To take it away: `claude mcp remove --scope user live-view`.

## Try it without any sessions

```powershell
python demo/demo.py
```

This opens the window with three made-up sessions. It needs Python, nothing else.

## Build it

You need Windows 10 or 11 and [MinGW-w64](https://www.mingw-w64.org/) with g++ 13 or newer, in your PATH or in `C:\mingw64`.
Then double-click `build.bat`. It has been built with g++ 15.2.
This makes `ClaudeLiveView.exe` and `live-view-mcp.exe`. `ClaudeLiveView.exe --test` runs the built-in checks.

## Private

Everything stays on your PC. The program has no network code.
Passwords, keys and tokens it recognises are hidden on screen. It cannot recognise every secret, so look before you share a picture of it.

## How heavy it is

It waits until Windows says that a file has changed, and draws only then, at most twice a second. While code is being written out or a drawing grows, it draws that part ten times a second. Minimised, it stops listening.
Measured on one 12-thread PC with several sessions working:

| | Processor | Memory |
| --- | --- | --- |
| Window open | 0.9 to 5.2 % of one core | 44 to 47 MB |
| Minimised | 0 % | 37 to 45 MB |

With the processor at 100 % from other work, it took up to 6.7 % of one core and 50 MB. New code written out every five seconds in the demo took 1.6 % of one core. Starting up takes 1 to 3 seconds of processor time.

## What it covers

- Every Claude Code session on this PC, in every project: from the desktop app, a terminal or a code editor. Helper agents, background commands and scheduled runs on this PC are part of that.
- **Not normal chats in the desktop app or on claude.ai.** They live on Anthropic's servers. What the app keeps of them on the PC lies together with your sign-in, so this program does not touch it.
- **Not Cowork tasks.** Not supported: there were none on the PC where this was made, so it could not be tested.
- **Not cloud sessions, or work on another computer or phone.** Their files are not on this PC.

## What it cannot show

- Code arrives here when Claude has finished that step. The live writing is a quick replay of it, not the very moment Claude thinks of each letter.
- When several commands start together, their results appear when all of them are done.
- Thinking is not in the files, so it only says that Claude is thinking.
- It reads at most the last 40 MB of each session, so very long sessions miss their early part.
- Clips and sounds that Windows itself cannot play have no preview. 3D models can be `.glb`, `.gltf`, `.obj`, `.stl` or `.bbmodel`.
- Claude Code can change how it stores its sessions. Then this program needs an update.

## Settings

All optional. Put a file `settings.ini` next to the program:

```ini
# A file or folder that exists while something heavy runs on the PC.
# The text in the file (or in a file called "who" in the folder) is shown at the top.
busy = C:\work\busy
# A file that shows a line of your own while it exists.
flag = C:\work\recording.flag
flag_text = Recording, please keep it quiet.
# Show new code at once instead of writing it out.
typing = off
```

If Claude Code uses another folder, set `CLAUDE_CONFIG_DIR` as you do for Claude Code, or start with `--claude <folder>`.

## Files

| File | What is in it |
| --- | --- |
| `src/main.cpp` | Window, pages, drawing |
| `src/data.cpp` | Reads the sessions |
| `src/art.cpp`, `src/mcp.cpp` | Live drawings, and the tools for Claude |
| `src/mesh.cpp` | Loads and draws 3D models |
| `src/media.cpp` | Pictures, clips, sounds |
| `src/util.cpp` | Text, files, hiding secrets |
| `src/test.cpp` | The checks |

A hobby project. It is not made or supported by Anthropic.
