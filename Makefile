CC ?= clang
CFLAGS = -O3 -Wall -Wextra -std=c11 -Isrc
OBJCFLAGS = -O3 -Wall -Wextra -fobjc-arc -Isrc
LDFLAGS = -framework Foundation -framework Cocoa

CORE_SRCS = src/arena.c src/lexer.c src/parser.c src/heal.c src/codegen_arm64.c src/codegen_x86_64.c
MAC_SRCS = $(CORE_SRCS) src/macho.c src/elf.c src/zax_gui_common.c src/zax_gui_macos.m src/ZaxCompiler.m src/main.m

all: zaxc

zaxc: $(MAC_SRCS) src/zax.h src/ZaxCompiler.h
	$(CC) $(CFLAGS) -c src/arena.c -o src/arena.o
	$(CC) $(CFLAGS) -c src/lexer.c -o src/lexer.o
	$(CC) $(CFLAGS) -c src/parser.c -o src/parser.o
	$(CC) $(CFLAGS) -c src/heal.c -o src/heal.o
	$(CC) $(CFLAGS) -c src/codegen_arm64.c -o src/codegen_arm64.o
	$(CC) $(CFLAGS) -c src/codegen_x86_64.c -o src/codegen_x86_64.o
	$(CC) $(CFLAGS) -c src/macho.c -o src/macho.o
	$(CC) $(CFLAGS) -c src/elf.c -o src/elf.o
	$(CC) $(CFLAGS) -c src/zax_gui_common.c -o src/zax_gui_common.o
	$(CC) $(OBJCFLAGS) -c src/zax_gui_macos.m -o src/zax_gui_macos.o
	$(CC) $(OBJCFLAGS) -c src/ZaxCompiler.m -o src/ZaxCompiler.o
	$(CC) $(OBJCFLAGS) -c src/main.m -o src/main.o
	$(CC) src/*.o $(LDFLAGS) -o zaxc

portable: $(CORE_SRCS) src/elf.c src/main_portable.c src/zax.h
	$(CC) $(CFLAGS) $(CORE_SRCS) src/elf.c src/main_portable.c -o zaxc

clean:
	rm -f src/*.o zaxc zaxc.exe tests/*.out tests/*.healed
