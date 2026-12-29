EE_BIN = chapolin_arena.elf
EE_OBJS = src/main.o
EE_INCS = -Iinclude
EE_CFLAGS += -O2 -G0 -Wall $(EE_INCS)
EE_LIBS = -ldebug -lpad

all: $(EE_BIN)

clean:
	 rm -f $(EE_BIN) $(EE_OBJS)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
