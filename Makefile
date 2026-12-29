EE_BIN = chapolin_arena.elf
EE_OBJS = src/main.o
EE_INCS = -Iinclude -I$(GSKIT)/include
EE_LDFLAGS += -L$(GSKIT)/lib
EE_CFLAGS += -O2 -G0 -Wall $(EE_INCS)
EE_LIBS = -lgskit -ldmakit -lpad -lm

all: $(EE_BIN)

clean:
	 rm -f $(EE_BIN) $(EE_OBJS)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
