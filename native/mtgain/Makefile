# mtgain: MyTube's volume leveling tool (README.md).
#
#   make test     host build + test/test_mtgain.py (needs ffmpeg and Python 3)
#   make target   build/target/mtgain: a static x86-64 binary (no loader or glibc version on the head unit to
#                 match; libc only), what driveview-d/build.sh strips into driveview-d/prebuilt/mtgain
#   make tables   aac_tables.h again from FFmpeg's libavcodec/aactab.c (AACTAB=path/to/aactab.c)

CC      ?= cc
PYTHON  ?= python3
BUILD   ?= build
CFLAGS   = -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror

.PHONY: all test target tables clean
all: test

$(BUILD)/host/mtgain: mtgain.c aac_tables.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -g -o $@ mtgain.c -lm

test: $(BUILD)/host/mtgain
	MTGAIN=$(BUILD)/host/mtgain $(PYTHON) -I test/test_mtgain.py

target: $(BUILD)/target/mtgain
$(BUILD)/target/mtgain: mtgain.c aac_tables.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -static -o $@ mtgain.c -lm
	readelf -h $@ | grep -q 'Machine:.*X86-64'
	! readelf -l $@ | grep -q INTERP   # static: no program interpreter

tables:
	$(PYTHON) -I tools/gen_tables.py $(AACTAB) > aac_tables.h

clean:
	rm -rf $(BUILD)
