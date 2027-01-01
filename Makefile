# make             wheelg29.elf (needs PS5_PAYLOAD_SDK, see README.md)
# make -j4 test    the tests that run on this computer
# make test-usb    the wheel code against a made-up wheel (needs the SDK's USB headers)
# make demo        the settings page with a made-up drive, at http://localhost:8920
T := build
WARN := -Wall -Wextra -Werror
HOST := cc $(WARN) -g -fsanitize=address,undefined
SRC := $(addprefix src/,wheelg29.c hookcore.c g920usb.c classic.c tuning.c web.c g920.c probe_common.c)
TESTS := g920 classic tuning hookcore

.DEFAULT_GOAL := wheelg29.elf
.PHONY: test test-usb demo clean $(TESTS:%=run-%)

ifneq ($(filter-out test test-usb demo clean run-% src/webpage.inc,$(or $(MAKECMDGOALS),wheelg29.elf)),)
ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is not set, see README.md)
endif
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

wheelg29.elf: $(SRC) $(wildcard src/*.h) src/hookblob.inc src/webpage.inc
	$(CC) $(WARN) -O2 -g -o $@ $(SRC) -lpthread
	$(STRIP) --strip-debug $@

src/webpage.inc: web/index.html
	xxd -i < $< > $@

test: $(TESTS:%=run-%)

$(T):
	mkdir -p $@

run-g920: | $(T)
	$(HOST) tests/test_g920.c src/g920.c -o $(T)/g920 && $(T)/g920
run-classic: | $(T)
	$(HOST) tests/test_classic.c src/classic.c -o $(T)/classic && $(T)/classic
run-tuning: | $(T)
	$(HOST) tests/test_tuning.c src/tuning.c src/classic.c -lm -o $(T)/tuning && $(T)/tuning
# the hook is x86-64 code; Rosetta runs it on a Mac with Apple silicon
run-hookcore: | $(T)
	cc -arch x86_64 $(WARN) -g tests/test_hookcore.c src/hookcore.c -o $(T)/hookcore && $(T)/hookcore > $(T)/hookcore.log && tail -1 $(T)/hookcore.log

# only the USB headers of the SDK: its others would replace this computer's own
test-usb: | $(T)
	mkdir -p $(T)/inc/dev $(T)/inc/sys
	cp -R $(PS5_PAYLOAD_SDK)/target/include/dev/usb $(T)/inc/dev/
	echo '#include <stdint.h>' > $(T)/inc/sys/stdint.h
	cc '-D__packed=__attribute__((packed))' '-D__aligned(x)=__attribute__((aligned(x)))' -DUSB_SHORT_XFER_OK=0x04 -D_USB_USBDI_H_ \
	  -Wall -Wextra -g -fsanitize=address,undefined -I$(T)/inc tests/test_g920usb.c src/g920.c src/classic.c -o $(T)/g920usb && $(T)/g920usb

demo: src/webpage.inc | $(T)
	$(HOST) tests/webdemo.c src/web.c src/tuning.c src/classic.c -lm -lpthread -o $(T)/webdemo
	$(T)/webdemo $(T)/demo 8920

clean:
	rm -rf $(T) wheelg29.elf src/webpage.inc
