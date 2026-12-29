CC = i686-w64-mingw32-gcc
CXX = i686-w64-mingw32-g++-posix
CFLAGS = -std=gnu11 -O2 -Wall -Wextra
CXXFLAGS = -std=gnu++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE
MINHOOK = $(wildcard third_party/minhook/src/*.c third_party/minhook/src/hde/*32.c)

all: build/VLRLauncher.exe build/VLRStoryMode.dll

build:
	mkdir -p build

build/guide_text.h: launcher/guide.txt | build
	{ echo 'static const char GUIDE_TEXT[] ='; sed 's/\\/\\\\/g; s/"/\\"/g; s/.*/"&\\n"/' $<; echo ';'; } > $@

build/VLRLauncher.exe: launcher/main.c launcher/hidpads.c launcher/hidpads.h launcher/desktop.cpp launcher/overlay.cpp launcher/guide.cpp launcher/guide.h build/guide_text.h launcher/common.h plugin/shared.h launcher/VLRLauncher.ini | build
	$(CC) $(CFLAGS) -DUNICODE -D_UNICODE -c -o build/main.o launcher/main.c
	$(CC) $(CFLAGS) -DUNICODE -D_UNICODE -c -o build/hidpads.o launcher/hidpads.c
	$(CXX) $(CXXFLAGS) -c -o build/overlay.o launcher/overlay.cpp
	$(CXX) $(CXXFLAGS) -Ibuild -c -o build/guide.o launcher/guide.cpp
	$(CXX) $(CXXFLAGS) -c -o build/desktop.o launcher/desktop.cpp
	$(CXX) -municode -mwindows -static -o $@ build/main.o build/hidpads.o build/overlay.o build/guide.o build/desktop.o -lgdiplus -lwinmm -lshell32 -lole32 -loleaut32 -luuid -lgdi32 -lhid -lsetupapi
	cp launcher/VLRLauncher.ini build/

build/story_lua.h: plugin/story.lua | build
	{ echo 'static const char STORY_LUA[] ='; sed 's/\\/\\\\/g; s/"/\\"/g; s/.*/"&\\n"/' $<; echo ';'; } > $@

build/VLRStoryMode.dll: plugin/plugin.c plugin/pads.c plugin/pads.h plugin/visuals.c plugin/visuals.h plugin/lips.c plugin/lips.h plugin/textures.c plugin/textures.h plugin/scene.c plugin/shapes.c plugin/contact.c plugin/contact.h plugin/highlights.c plugin/highlights.h plugin/pace.c plugin/pace.h plugin/scene.h plugin/shapes.h plugin/shared.h build/story_lua.h
	$(CC) $(CFLAGS) -Ibuild -shared -static -o $@ plugin/plugin.c plugin/pads.c plugin/visuals.c plugin/lips.c plugin/textures.c plugin/scene.c plugin/shapes.c plugin/contact.c plugin/highlights.c plugin/pace.c $(MINHOOK) -lwinmm -lole32 -lwindowscodecs -lgdi32

# Stand-in game for testing under Wine. LUA_SRC is a Lua 5.1 source folder.
build/fake/ze2.exe: $(wildcard tests/*) | build
	mkdir -p build/fake
	$(CC) $(CFLAGS) -shared -static -o build/fake/XINPUT1_3.dll tests/fake_xinput.c tests/xinput1_3.def
	$(CC) $(CFLAGS) -shared -static -o build/fake/DINPUT8.dll tests/fake_dinput.c tests/dinput8.def
	$(CC) $(CFLAGS) -shared -static -o build/fake/steam_api.dll tests/fake_steam.c
	$(CC) -O1 -w -I$(LUA_SRC) -o $@ tests/fake_game.c $(filter-out %/lua.c %/luac.c %/print.c,$(wildcard $(LUA_SRC)/*.c)) -static -lxinput1_3 -ldinput8 build/fake/steam_api.dll
	cp tests/game.lua build/fake/

clean:
	rm -rf build

.PHONY: all clean
