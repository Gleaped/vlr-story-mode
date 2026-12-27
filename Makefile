CC = i686-w64-mingw32-gcc
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -municode -mwindows -static

build/VLRLauncher.exe: launcher/main.c launcher/VLRLauncher.ini
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ launcher/main.c -lshell32 -lole32
	cp launcher/VLRLauncher.ini build/

clean:
	rm -rf build

build/extract_scripts.exe: tools/extract_scripts.c
	mkdir -p build
	$(CC) -std=gnu11 -O2 -Wall -Wextra -static -o $@ $<
