# Claude Live View

A small Windows program that shows what [Claude Code](https://claude.com/claude-code) is doing right now, and what it is making.
It only reads. It never changes a file and never steers a session.

![Overview](docs/overview.png)

*The pictures on this page show made-up projects.*

## What you see

- **Left:** every session in every project, with one plain sentence about what it is doing, and whether it waits for you.
- **Overview:** the same sessions as cards, with the project, the helpers and the commands that run in the background. Click one to follow it.
- **Code:** what is written and changed, newest on top. Red lines went out, green lines came in.
- **Commands:** what each command is for in plain words, and its latest output. Click one to see the exact command.
- **Things made:** pictures, 3D models, clips and sounds. Click one to see it large, turn it or play it.
- **Today:** the day as a simple list.

![Code page](docs/code.png)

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
| 1 to 5 | Go to a page |
| Wheel, arrows, Page Up, Page Down, Home | Scroll |
| Ctrl and + or - or 0 | Larger, smaller or normal text |
| Left, Right | Next thing in the large view |
| Space | Play or pause |
| Esc | Close the large view |

## Try it without any sessions

```powershell
python demo/demo.py
```

This opens the window with three made-up sessions. It needs Python, nothing else.

## Build it

You need Windows 10 or 11 and [MinGW-w64](https://www.mingw-w64.org/) with g++ 13 or newer, in your PATH or in `C:\mingw64`.
Then double-click `build.bat`. It has been built with g++ 15.2.
`ClaudeLiveView.exe --test` runs the built-in checks.

## Private

Everything stays on your PC. The program has no network code.
Passwords, keys and tokens it recognises are hidden on screen. It cannot recognise every secret, so look before you share a picture of it.

## How heavy it is

It waits until Windows says that a file has changed, and draws only then, at most twice a second. Minimised, it stops listening.
Measured on one 12-thread PC with several sessions working:

| | Processor | Memory |
| --- | --- | --- |
| Window open | 0.9 to 2.7 % of one core | 44 to 47 MB |
| Minimised | 0 % | 37 to 45 MB |

With the processor at 100 % from other work, it took up to 6.7 % of one core and 50 MB. Starting up takes 1 to 3 seconds of processor time.

## What it covers

- Every Claude Code session on this PC, in every project: from the desktop app, a terminal or a code editor. Helper agents, background commands and scheduled runs on this PC are part of that.
- **Not normal chats in the desktop app or on claude.ai.** They live on Anthropic's servers. What the app keeps of them on the PC lies together with your sign-in, so this program does not touch it.
- **Not Cowork tasks.** Not supported: there were none on the PC where this was made, so it could not be tested.
- **Not cloud sessions, or work on another computer or phone.** Their files are not on this PC.

## What it cannot show

- Text and code appear when Claude has finished that step, not letter by letter.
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
```

If Claude Code uses another folder, set `CLAUDE_CONFIG_DIR` as you do for Claude Code, or start with `--claude <folder>`.

## Files

| File | What is in it |
| --- | --- |
| `src/main.cpp` | Window, pages, drawing |
| `src/data.cpp` | Reads the sessions |
| `src/mesh.cpp` | Loads and draws 3D models |
| `src/media.cpp` | Pictures, clips, sounds |
| `src/util.cpp` | Text, files, hiding secrets |
| `src/test.cpp` | The checks |

A hobby project. It is not made or supported by Anthropic.
