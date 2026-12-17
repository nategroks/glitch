CC      ?= cc
CFLAGS  ?= -O2
LDFLAGS ?=
LIBS     = -lpng -lz -lcurl

# Hardening on by default; dpkg-buildflags (debian/rules) and the caller's
# CPPFLAGS/CFLAGS/LDFLAGS are added on top, never replaced.
WARN     = -Wall -Wextra -Wformat=2 -Wno-unused-parameter
# _FORTIFY_SOURCE=2 only where nobody chose a level yet: not the flags (dpkg-buildflags
# gives 3) and not the compiler (Ubuntu's gcc defaults to 3 at -O2).
# A later -D_FORTIFY_SOURCE=2 would silently lower those to 2.
FORTIFY := $(if $(findstring _FORTIFY_SOURCE,$(CPPFLAGS) $(CFLAGS)),,$(if $(shell $(CC) $(CFLAGS) -dM -E -x c /dev/null 2>/dev/null | grep _FORTIFY_SOURCE),,-D_FORTIFY_SOURCE=2))
HARDEN   = -fstack-protector-strong -fPIE $(FORTIFY)
HARDEN_LD = -pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack

SRC_DIR=src
OBJ_DIR=build
BIN=glitch
GEN_ASSETS=scripts/gen-default-assets.sh

.DEFAULT_GOAL := $(BIN)

INCLUDES=-I$(SRC_DIR)
SRCS=$(SRC_DIR)/glitch.c $(SRC_DIR)/img.c $(SRC_DIR)/wolf.c $(SRC_DIR)/wolfart.c
OBJS=$(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
HDRS=$(wildcard $(SRC_DIR)/*.h)

.PHONY: clean lean minimal check

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(HARDEN) -o $@ $(OBJS) $(LDFLAGS) $(HARDEN_LD) -lm $(LIBS)

$(SRC_DIR)/colors.h $(SRC_DIR)/shape.h: $(GEN_ASSETS)
	$(GEN_ASSETS)

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c $(HDRS) $(SRC_DIR)/colors.h $(SRC_DIR)/shape.h | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(INCLUDES) $(WARN) $(HARDEN) $(CFLAGS) -c $< -o $@

lean: CFLAGS+=-O2 -pipe -march=native -fno-plt
lean: LDFLAGS+=-s
lean: $(BIN)

minimal: CFLAGS+=-DMINIMAL_BUILD
minimal: LIBS=-lpng -lz
minimal: $(BIN)

# offline: runs glitch in throwaway homes; every test runs, any failure fails the target
check: $(BIN)
	@fail=0; for t in tests/*.sh; do bash $$t ./$(BIN) || fail=1; done; exit $$fail

clean:
	rm -f $(BIN) $(OBJS) $(SRC_DIR)/colors.h $(SRC_DIR)/shape.h src/*.o glitch.o img.o
