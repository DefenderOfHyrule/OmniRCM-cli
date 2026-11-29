UNAME_S := $(shell uname -s)

CC      ?= cc
CFLAGS  += -std=gnu99 -Wall -Wextra -Iinclude
LDFLAGS +=

IS_WINDOWS := $(if $(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)),1,)

ifeq ($(UNAME_S),Linux)
    CFLAGS  += -pthread
    LDFLAGS += -pthread
endif
ifeq ($(UNAME_S),FreeBSD)
    CFLAGS  += -pthread
    LDFLAGS += -lpthread
endif

BUNDLED_DYLIB := libs/macos/libusb-omnircm.dylib
BUNDLED_HDRS  := libs/include/libusb-1.0/libusb.h

ifeq ($(UNAME_S),Darwin)
    ifneq ($(wildcard $(BUNDLED_DYLIB)),)
        USE_BUNDLED := 1
        ifneq ($(wildcard $(BUNDLED_HDRS)),)
            CFLAGS += -Ilibs/include/libusb-1.0
        else
            _HDR := $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
            ifneq ($(_HDR),)
                CFLAGS += $(_HDR)
            else ifneq ($(wildcard /opt/homebrew/include/libusb-1.0/libusb.h),)
                CFLAGS += -I/opt/homebrew/include/libusb-1.0
            else ifneq ($(wildcard /usr/local/include/libusb-1.0/libusb.h),)
                CFLAGS += -I/usr/local/include/libusb-1.0
            else
                $(error libusb headers not found. Run: brew install libusb)
            endif
        endif
        LDFLAGS += -Wl,-sectcreate,__TEXT,__libusb_dylib,$(BUNDLED_DYLIB)
    endif
endif

ifeq ($(IS_WINDOWS),1)
    USE_BUNDLED := 1
    CFLAGS  += -Ilibs/include/libusb-1.0 -Ilibs/include/libwdi
    LDFLAGS += libs/windows/libwdi.a libs/windows/libusb-1.0.a \
               -lsetupapi -lole32 -lshell32 -ladvapi32 -luser32 -lgdi32 -lpthread \
               -static -static-libgcc
endif

ifeq ($(USE_BUNDLED),)
    LIBUSB_FLAGS := $(shell pkg-config --cflags --libs libusb-1.0 2>/dev/null)
    ifeq ($(LIBUSB_FLAGS),)
        LIBUSB_FLAGS := $(shell sh find-libusb.sh)
    endif
    CFLAGS  += $(LIBUSB_FLAGS)
    LDFLAGS += $(LIBUSB_FLAGS)
endif

OBJS = src/rcm_payload.o \
       src/rcm_inject.o  \
       src/settings.o    \
       src/payload_mgr.o \
       src/autostart.o   \
       src/ehci_patch.o  \
       src/perms_install.o \
       src/libusb_macos_embed.o \
       src/tui.o         \
       src/main.o

ifeq ($(IS_WINDOWS),1)
    OBJS += src/term_io_win.o src/wdi_install.o src/rcm_usb_win.o src/tray_win.o
    EXE  := omnircm-cli.exe
else
    OBJS += src/term_io_posix.o src/rcm_usb.o
    EXE  := omnircm-cli
endif

.SUFFIXES: .c .o

all: $(EXE)

$(EXE): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

.c.o:
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) omnircm-cli omnircm-cli.exe

.PHONY: all clean
