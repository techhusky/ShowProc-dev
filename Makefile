#--------------------------------------------------------------------------------
#	ShowProc - vbcc cross-compiler makefile (GNU make)
#
#	Requires the VBCC and NDK32 environment variables to point at the vbcc
#	installation and the AmigaOS 3.2 NDK, with $(VBCC)/bin in the PATH.
#	SAS/C builds are unaffected: run "sc ShowProc.c" in src/ (uses SCOPTIONS).
#--------------------------------------------------------------------------------

VC      ?= vc
CONFIG  ?= +aos68k

SRCDIR  := src
OUTDIR  := build
TARGET  := $(OUTDIR)/ShowProc

SRCS    := $(SRCDIR)/ShowProc.c
HDRS    := $(SRCDIR)/ShowProc.h $(SRCDIR)/ShowProc_rev.h

# Mirrors SCOPTIONS: size optimization, small code/data, stripped executable
CFLAGS  ?= -c99 -O2 -size -sc -sd
LIBS    := -lamigas -lautos -lvcs

.PHONY: all clean check-env

all: $(TARGET)

$(TARGET): $(SRCS) $(HDRS) | check-env $(OUTDIR)
	$(VC) $(CONFIG) $(CFLAGS) -I$(NDK32)/Include_H -o $@ $(SRCS) $(LIBS)

$(OUTDIR):
	mkdir -p $@

check-env:
	@test -n "$(VBCC)" || { echo "VBCC is not set"; exit 1; }
	@test -d "$(NDK32)/Include_H" || { echo "NDK32 is not set or has no Include_H"; exit 1; }

clean:
	rm -rf $(OUTDIR)
