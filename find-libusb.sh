#!/bin/sh

try_pkgconfig() {
    if pkg-config --exists libusb-1.0 2>/dev/null; then
        flags=$(pkg-config --cflags --libs libusb-1.0)
        libdir=$(pkg-config --variable=libdir libusb-1.0 2>/dev/null)

        case "$(uname -s)" in
            Darwin) echo "$flags" ;;
            *)      echo "$flags${libdir:+ -Wl,-rpath,$libdir}" ;;
        esac
        return 0
    fi
    return 1
}

try_pkgconfig && exit 0

for pcdir in \
    /opt/homebrew/lib/pkgconfig \
    /opt/homebrew/share/pkgconfig \
    /usr/local/lib/pkgconfig \
    /usr/local/libdata/pkgconfig \
    /opt/local/lib/pkgconfig \
    /usr/lib/pkgconfig \
    /usr/lib/x86_64-linux-gnu/pkgconfig \
    /usr/lib/aarch64-linux-gnu/pkgconfig \
    /usr/lib64/pkgconfig
do
    [ -d "$pcdir" ] || continue
    PKG_CONFIG_PATH="${pcdir}${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export PKG_CONFIG_PATH
    try_pkgconfig && exit 0
done

for prefix in \
    /opt/homebrew \
    /usr/local \
    /opt/local \
    /usr
do
    if [ -f "$prefix/include/libusb-1.0/libusb.h" ]; then
        case "$(uname -s)" in
            Darwin) echo "-I$prefix/include/libusb-1.0 -L$prefix/lib -lusb-1.0" ;;
            *)      echo "-I$prefix/include/libusb-1.0 -L$prefix/lib -Wl,-rpath,$prefix/lib -lusb-1.0" ;;
        esac
        exit 0
    fi
done

case "$(uname -s)" in
    FreeBSD|DragonFly) echo "-lusb" ;;
    *)                 echo "-lusb-1.0" ;;
esac
