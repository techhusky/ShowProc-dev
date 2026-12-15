#--------------------------------------------------------------------------------
#	ShowProc - vbcc cross-compiler makefile (GNU make)
#
#	Requires the VBCC and NDK32 environment variables to point at the vbcc
#	installation and the AmigaOS 3.2 NDK, with $(VBCC)/bin in the PATH.
#	The MUI frontend additionally requires MUISDK (the MUI 3.8 SDK includes)
#	and NLLIB (the NList class library, for sortable columns).
#	SAS/C builds are unaffected: run "sc ShowProc.c" in src/ (uses SCOPTIONS).
#--------------------------------------------------------------------------------

VC      ?= vc
CONFIG  ?= +aos68k
NLLIB   ?= $(HOME)/amiga/MCC_NList

SRCDIR  := src
OUTDIR  := build

TARGET      := $(OUTDIR)/ShowProc
TARGET_GUI  := $(OUTDIR)/ShowProcMUI

SRCS        := $(SRCDIR)/ShowProc.c $(SRCDIR)/ShowProcCore.c
SRCS_GUI    := $(SRCDIR)/ShowProcMUI.c $(SRCDIR)/ShowProcCore.c
HDRS        := $(SRCDIR)/ShowProc.h $(SRCDIR)/ShowProcCore.h $(SRCDIR)/ShowProc_rev.h

# Mirrors SCOPTIONS: size optimization, small code/data, stripped executable
CFLAGS  ?= -c99 -O2 -size -sc -sd
LIBS    := -lamigas -lautos -lvcs

VER     := $(shell sed -n 's/^#define[[:space:]]*VERSION[[:space:]]*\([0-9][0-9]*\).*/\1/p' $(SRCDIR)/ShowProc_rev.h)
REV     := $(shell sed -n 's/^#define[[:space:]]*REVISION[[:space:]]*\([0-9][0-9]*\).*/\1/p' $(SRCDIR)/ShowProc_rev.h)
ZIP     := ShowProc-$(VER).$(REV).zip

.PHONY: all clean zip-pkg check-env check-mui check-nlist

all: $(TARGET) $(TARGET_GUI)

$(TARGET): $(SRCS) $(HDRS) | check-env $(OUTDIR)
	$(VC) $(CONFIG) $(CFLAGS) -I$(NDK32)/Include_H -o $@ $(SRCS) $(LIBS)

$(TARGET_GUI): $(SRCS_GUI) $(HDRS) | check-env check-mui check-nlist $(OUTDIR)
	$(VC) $(CONFIG) $(CFLAGS) -I$(MUISDK) -I$(NLLIB)/Developer/C/include -I$(NDK32)/Include_H -o $@ $(SRCS_GUI) $(LIBS)

$(OUTDIR):
	mkdir -p $@

check-env:
	@test -n "$(VBCC)" || { echo "VBCC is not set"; exit 1; }
	@test -d "$(NDK32)/Include_H" || { echo "NDK32 is not set or has no Include_H"; exit 1; }

check-mui:
	@test -n "$(MUISDK)" || { echo "MUISDK is not set"; exit 1; }
	@test -d "$(MUISDK)/libraries" || { echo "MUISDK is not set or has no libraries dir"; exit 1; }

check-nlist:
	@test -d "$(NLLIB)/Developer/C/include/mui" || { echo "NLLIB is not set or has no Developer/C/include/mui dir"; exit 1; }

zip-pkg: all
	@tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	mkdir -p "$$tmp/ShowProc"; \
	cp $(OUTDIR)/* ShowProc.help ShowProcMUI.help ShowProcMUI.info README.md "$$tmp/ShowProc/"; \
	(cd "$$tmp" && zip -qr "$(CURDIR)/$(ZIP)" ShowProc); \
	echo "Created $(ZIP)"

clean:
	rm -rf $(OUTDIR)
