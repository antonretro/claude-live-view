# Only what changed is compiled again. Start it through build.bat.
CXXFLAGS = -std=c++20 -O2 -Wall -Wextra -Wno-cast-function-type -Wno-missing-field-initializers -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -MMD
OBJ = obj/util.o obj/data.o obj/mesh.o obj/media.o obj/art.o obj/mcp.o obj/main.o obj/test.o obj/app.o
LIBS = -ld2d1 -ldwrite -lwindowscodecs -lmfplay -lmfreadwrite -lmfplat -lmfuuid -ldwmapi -lole32 -loleaut32 -lpropsys -lshlwapi -lshell32 -luuid -lgdi32 -luser32

all: ClaudeLiveView.exe live-view-mcp.exe
# the drawing tools for Claude, a program of its own so that it can stay small
live-view-mcp.exe: src/mcp.cpp src/art.cpp src/util.cpp src/art.h src/util.h src/mesh.h
	g++ $(filter-out -MMD,$(CXXFLAGS)) -DMCP_MAIN -static -s -mwindows -o $@ src/mcp.cpp src/art.cpp src/util.cpp -lole32 -lshell32
ClaudeLiveView.exe: $(OBJ)
	g++ -static -s -mwindows -municode -o $@ $(OBJ) $(LIBS)
obj/%.o: src/%.cpp
	g++ $(CXXFLAGS) -c $< -o $@
obj/app.o: app.rc app.ico app.manifest
	windres app.rc -o $@
-include $(OBJ:.o=.d)
