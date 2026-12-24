CC          := i686-w64-mingw32-gcc
SRC         := netio_proxy.c
DEF         := NetIO.def
TARGET      := NetIO.dll

CFLAGS      := -O2 -Wno-cast-function-type
LDFLAGS     := -shared -Wl,--image-base=0x20000000
LDLIBS      := -lws2_32



WINEPREFIX  ?= $(HOME)/.wine
INSTALL_DIR := $(WINEPREFIX)/drive_c/Program Files (x86)/Alwin32

ORIG_SIZE   := 154112
ORIG_SHA256 := 7a32b70d4fcb5ccf1ce59c94c9f8edf698e7928720524d1565a0731cf6eb4f27

.PHONY: all install clean

all: $(TARGET)

$(TARGET): $(SRC) $(DEF)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC) $(DEF) $(LDLIBS)

install: $(TARGET)
	@mkdir -p "$(INSTALL_DIR)"
	@dir="$(INSTALL_DIR)"; \
	orig="$$dir/NetIO.dll.orig"; \
	real="$$dir/NetIO_real.dll"; \
	cur="$$dir/$(TARGET)"; \
	if [ ! -f "$$orig" ] || [ ! -f "$$real" ]; then \
		if [ ! -f "$$cur" ]; then \
			echo "error: missing $$orig/$$real and no existing $$cur to back up" >&2; \
			exit 1; \
		fi; \
		if [ -n "$(ORIG_SHA256)" ]; then \
			actual_sha=$$(sha256sum "$$cur" | awk '{print $$1}'); \
			if [ "$$actual_sha" != "$(ORIG_SHA256)" ]; then \
				echo "error: $$cur sha256 mismatch (got $$actual_sha, expected $(ORIG_SHA256))" >&2; \
				exit 1; \
			fi; \
		else \
			actual_size=$$(wc -c < "$$cur"); \
			if [ "$$actual_size" -ne "$(ORIG_SIZE)" ]; then \
				echo "error: $$cur is $$actual_size bytes, expected $(ORIG_SIZE)" >&2; \
				exit 1; \
			fi; \
		fi; \
		[ -f "$$orig" ] || cp -p "$$cur" "$$orig"; \
		[ -f "$$real" ] || cp -p "$$cur" "$$real"; \
	fi
	@cp "$(TARGET)" "$(INSTALL_DIR)/$(TARGET)"
	@echo "Installed $(TARGET) to $(INSTALL_DIR)"

uninstall:
	@dir="$(INSTALL_DIR)"; \
	orig="$$dir/NetIO.dll.orig"; \
	real="$$dir/NetIO_real.dll"; \
	dst="$$dir/$(TARGET)"; \
	if [ -f "$$orig" ]; then \
		src="$$orig"; \
	elif [ -f "$$real" ]; then \
		src="$$real"; \
	else \
		echo "error: neither $$orig nor $$real exists in $$dir" >&2; \
		exit 1; \
	fi; \
	cp -p "$$src" "$$dst"; \
	rm -f "$$real"; \
	echo "Restored $$dst from $$src and removed $$real"

clean:
	rm -f $(TARGET)