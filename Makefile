EE_BIN = chapolin_arena.elf
EE_OBJS = src/main.o
EE_INCS = -Iinclude -I$(GSKIT)/include
EE_LDFLAGS += -L$(GSKIT)/lib
EE_CFLAGS += -O2 -G0 -Wall $(EE_INCS)
EE_LIBS = -lgskit -ldmakit -lpad -lm

.PHONY: all clean
all: $(EE_BIN)

$(EE_BIN): $(EE_OBJS)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

ifndef PS2SDK
$(error PS2SDK nao definido. Configure o PS2SDK no ambiente de compilacao.)
endif

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
