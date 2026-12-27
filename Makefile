CC = i686-w64-mingw32-gcc
CXX = i686-w64-mingw32-g++-posix
CFLAGS = -std=gnu11 -O2 -Wall -Wextra
CXXFLAGS = -std=gnu++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE
MINHOOK = $(wildcard third_party/minhook/src/*.c third_party/minhook/src/hde/*32.c)

all: build/VLRLauncher.exe build/VLRStoryMode.dll

build:
	mkdir -p build

build/VLRLauncher.exe: launcher/main.c launcher/overlay.cpp launcher/common.h plugin/shared.h launcher/VLRLauncher.ini | build
	$(CC) $(CFLAGS) -DUNICODE -D_UNICODE -c -o build/main.o launcher/main.c
	$(CXX) $(CXXFLAGS) -c -o build/overlay.o launcher/overlay.cpp
	$(CXX) -municode -mwindows -static -o $@ build/main.o build/overlay.o -lgdiplus -lshell32 -lole32 -lgdi32
	cp launcher/VLRLauncher.ini build/

build/story_lua.h: plugin/story.lua | build
	{ echo 'static const char STORY_LUA[] ='; sed 's/\\/\\\\/g; s/"/\\"/g; s/.*/"&\\n"/' $<; echo ';'; } > $@

build/VLRStoryMode.dll: plugin/plugin.c plugin/shared.h build/story_lua.h
	$(CC) $(CFLAGS) -Ibuild -shared -static -o $@ plugin/plugin.c $(MINHOOK)

build/extract_scripts.exe: tools/extract_scripts.c | build
	$(CC) $(CFLAGS) -static -o $@ $<

# Stand-in game for testing under Wine. LUA_SRC is a Lua 5.1 source folder.
build/fake/ze2.exe: tests/fake_game.c tests/game.lua | build
	mkdir -p build/fake
	$(CC) -O1 -w -I$(LUA_SRC) -o $@ $< $(filter-out %/lua.c %/luac.c %/print.c,$(wildcard $(LUA_SRC)/*.c)) -static
	cp tests/game.lua build/fake/

clean:
	rm -rf build

.PHONY: all clean
