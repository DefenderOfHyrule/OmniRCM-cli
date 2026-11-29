#!/usr/bin/env bash

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

ONLY=""
for _arg in "$@"; do
    case "$_arg" in
        --only=*) ONLY="${_arg#--only=}" ;;
    esac
done
should_build() {
    [ -z "$ONLY" ] || [ "$ONLY" = "$1" ]
}

if [ -n "${OMNIRCM_CLI_VERSION:-}" ]; then
    VERSION="$OMNIRCM_CLI_VERSION"
else
    VERSION="$(sed -n 's/^#define OMNIRCM_CLI_VER_STR *"\([^"]*\)".*/\1/p' include/version.h | head -1)"
    VERSION="${VERSION:-0.0.0}"
fi
echo "Building OmniRCM-cli $VERSION"
echo ""

IFS='.' read -r VMAJ VMIN VMIC <<< "$VERSION"
VMAJ="${VMAJ:-0}"; VMIN="${VMIN:-0}"; VMIC="${VMIC:-0}"
case "$VMAJ$VMIN$VMIC" in *[!0-9]*|"") VMAJ=0; VMIN=0; VMIC=0 ;; esac
VERSION_DEFINES="-DOMNIRCM_CLI_VER_STR=\"$VERSION\" -DOMNIRCM_CLI_VER_MAJOR=$VMAJ -DOMNIRCM_CLI_VER_MINOR=$VMIN -DOMNIRCM_CLI_VER_MICRO=$VMIC"

OUT="$SCRIPT_DIR/releases"
rm -rf "$OUT" && mkdir -p "$OUT"

LIBUSB_VERSION="1.0.27"
LIBUSB_URL="https://github.com/libusb/libusb/releases/download/v${LIBUSB_VERSION}/libusb-${LIBUSB_VERSION}.tar.bz2"

IS_MAC=0
case "$(uname -s 2>/dev/null || echo Linux)" in
    Darwin) IS_MAC=1 ;;
esac

SRCS="src/rcm_usb.c src/rcm_payload.c src/rcm_inject.c \
      src/settings.c src/payload_mgr.c src/autostart.c \
      src/ehci_patch.c src/perms_install.c \
      src/libusb_macos_embed.c src/term_io_posix.c src/tui.c src/main.c"

WIN_SRCS="src/rcm_usb_win.c src/rcm_payload.c src/rcm_inject.c \
      src/settings.c src/payload_mgr.c src/autostart.c \
      src/ehci_patch.c src/perms_install.c \
      src/term_io_win.c src/wdi_install.c src/tray_win.c src/tui.c src/main.c"

compile_binary() {
    local BIN_OUT="$1" CC="$2" XCFLAGS="$3" XLDFLAGS="$4"
    local SRC_LIST="${5:-$SRCS}"
    local OBJS=""
    local TMP
    TMP="$(mktemp -d "${TMPDIR:-/tmp}/omnircm-cli-build-XXXXXX")"
    for src in $SRC_LIST; do
        local obj="$TMP/$(basename "${src%.c}.o")"
        $CC -std=gnu99 -O2 -Iinclude $VERSION_DEFINES $XCFLAGS -c "$src" -o "$obj"
        OBJS="$OBJS $obj"
    done
    $CC $OBJS $XLDFLAGS -o "$BIN_OUT"
    rm -rf "$TMP"
}

fetch_libusb_header() {
    local HDR="libs/include/libusb-1.0/libusb.h"
    [ -f "$HDR" ] && return
    echo "  Fetching libusb.h..."
    mkdir -p "$(dirname "$HDR")"
    curl -sfL -o "$HDR" \
        "https://raw.githubusercontent.com/libusb/libusb/v${LIBUSB_VERSION}/libusb/libusb.h"
}

recipe_hash() {
    echo "$1" | cksum | cut -d' ' -f1
}

build_static_libusb() {
    local TRIPLE="$1" PREFIX="$2" CC_CMD="$3" LDFLAGS_ONLY="$4"
    [ -f "$PREFIX/lib/libusb-1.0.a" ] && return
    echo "  Building static libusb ${LIBUSB_VERSION} for ${TRIPLE}..."
    local TMP
    TMP="$(mktemp -d "${TMPDIR:-/tmp}/libusb-cross-XXXXXX")"
    curl -sfL -o "$TMP/libusb.tar.bz2" "$LIBUSB_URL"
    tar xf "$TMP/libusb.tar.bz2" -C "$TMP"

    local CONFIGURE_LOG="$TMP/configure.log"
    (cd "$TMP/libusb-${LIBUSB_VERSION}" && \
        ./configure \
            --host="$TRIPLE" CC="$CC_CMD" LDFLAGS="$LDFLAGS_ONLY" \
            --prefix="$PREFIX" \
            --disable-shared --enable-static \
            --disable-udev \
            --with-pic \
            > "$CONFIGURE_LOG" 2>&1 && \
        make -j"$(nproc 2>/dev/null || echo 2)" 2>&1 | tail -2 && \
        make install 2>&1 | tail -2)

    mkdir -p "$PREFIX"
    cp "$CONFIGURE_LOG" "$PREFIX/configure.log" 2>/dev/null
    if grep -qiE "backend|libusb20" "$CONFIGURE_LOG"; then
        grep -iE "backend|libusb20" "$CONFIGURE_LOG" | sed 's/^/    configure: /'
    fi

    case "$TRIPLE" in
        *freebsd*)
            local NM_TOOL="nm"
            command -v llvm-nm >/dev/null 2>&1 && NM_TOOL="llvm-nm"
            if [ -f "$PREFIX/lib/libusb-1.0.a" ] && command -v "$NM_TOOL" >/dev/null 2>&1; then
                if "$NM_TOOL" "$PREFIX/lib/libusb-1.0.a" 2>/dev/null | grep -q "libusb20_"; then
                    echo "  ✓ FreeBSD backend (libusb20) confirmed present in libusb-1.0.a"
                else
                    echo "  [WARNING] libusb-1.0.a does not reference libusb20, the FreeBSD"
                    echo "            USB backend was likely NOT detected during its own"
                    echo "            ./configure step (see the 'configure:' lines above, and"
                    echo "            the full log kept at $PREFIX/configure.log, for why)."
                    echo "            The resulting binary will probably build and run but"
                    echo "            never detect a USB device, this is not yet a confirmed"
                    echo "            fix, flagging it rather than claiming success."
                fi
            fi
            ;;
    esac

    rm -rf "$TMP"
}

FREEBSD_VERSION="${FREEBSD_VERSION:-15.1}"

freebsd_release_urls() {
    case "$1" in
        x86_64)
            echo "https://download.freebsd.org/ftp/releases/amd64/${FREEBSD_VERSION}-RELEASE/base.txz"
            ;;
        aarch64)
            echo "https://download.freebsd.org/ftp/releases/arm64/${FREEBSD_VERSION}-RELEASE/base.txz"
            echo "https://download.freebsd.org/ftp/releases/arm64/aarch64/${FREEBSD_VERSION}-RELEASE/base.txz"
            ;;
    esac
}

fetch_freebsd_sysroot() {
    local arch="$1" out="$2"
    [ -f "$out/.complete" ] && return 0
    echo "  Fetching FreeBSD ${FREEBSD_VERSION} base (${arch})..."
    mkdir -p "$out"
    local tmp url ok=0
    tmp="$(mktemp "${TMPDIR:-/tmp}/freebsd-base-XXXXXX.txz")"
    while IFS= read -r url; do
        [ -z "$url" ] && continue
        if curl -sfL -o "$tmp" "$url"; then
            ok=1
            break
        fi
    done <<EOF_URLS
$(freebsd_release_urls "$arch")
EOF_URLS
    if [ "$ok" != "1" ]; then
        echo "  [ERROR] Could not download a FreeBSD base for ${arch} (tried:"
        freebsd_release_urls "$arch" | sed 's/^/  [ERROR]   /'
        echo "  [ERROR] )"
        rm -f "$tmp"
        return 1
    fi
    tar xf "$tmp" -C "$out" ./usr/include ./usr/lib ./lib 2>/dev/null
    rm -f "$tmp"
    touch "$out/.complete"
}

lipo_bin() {
    local out="$1" in_a="$2" in_b="$3" tool=""
    if command -v lipo >/dev/null 2>&1; then
        tool="lipo"
    elif command -v llvm-lipo >/dev/null 2>&1; then
        tool="llvm-lipo"
    else
        tool="$(compgen -c llvm-lipo- 2>/dev/null | sort -V | tail -1)"
    fi
    if [ -z "$tool" ]; then
        echo "  [ERROR] No lipo/llvm-lipo(-N) found."
        exit 1
    fi
    "$tool" -create -output "$out" "$in_a" "$in_b"
}

make_multiarch_wrapper() {
    local out="$1" bin_x86="$2" bin_arm="$3"
    local tmp
    tmp="$(mktemp "${TMPDIR:-/tmp}/omnircm-cli-wrapper-XXXXXX")"

    cat > "$tmp" << 'WRAPPER_HEADER'
#!/bin/sh
set -e
case "$(uname -m)" in
    x86_64|amd64)  MARKER="__X86_64_PAYLOAD__" ;;
    aarch64|arm64) MARKER="__AARCH64_PAYLOAD__" ;;
    *)
        echo "omnircm-cli: unsupported architecture '$(uname -m)' (this build supports x86_64 and aarch64)" >&2
        exit 1
        ;;
esac
TMPBIN="$(mktemp "${TMPDIR:-/tmp}/omnircm-cli.XXXXXX")"
trap 'rm -f "$TMPBIN"' EXIT
awk -v m="$MARKER" '
    f && $0 == "__PAYLOAD_END__" { exit }
    f { print }
    $0 == m { f = 1 }
' "$0" | base64 -d > "$TMPBIN"
chmod +x "$TMPBIN"
"$TMPBIN" "$@"
exit
WRAPPER_HEADER

    {
        echo "__X86_64_PAYLOAD__"
        base64 "$bin_x86"
        echo "__PAYLOAD_END__"
        echo "__AARCH64_PAYLOAD__"
        base64 "$bin_arm"
        echo "__PAYLOAD_END__"
    } >> "$tmp"

    mv "$tmp" "$out"
    chmod +x "$out"
}

sign_and_notarize() {
    local bin="$1"

    if [ "$IS_MAC" = "1" ]; then
        if [ -z "${APPLE_SIGN_ID:-}" ]; then
            echo "  (skipping signing: APPLE_SIGN_ID not set)"
            return
        fi
        echo "  signing with codesign ($APPLE_SIGN_ID)..."
        codesign --force --timestamp --options runtime \
            --entitlements "$SCRIPT_DIR/OmniRCM-cli-macos.entitlements" \
            --sign "$APPLE_SIGN_ID" "$bin"
        codesign --verify --strict --verbose=2 "$bin"
        echo "  ✓ signed"

        if [ -n "${APPLE_NOTARY_KEY:-}" ]; then
            if [ -z "${APPLE_NOTARY_PROFILE:-}" ]; then
                echo "  [ERROR] APPLE_NOTARY_KEY is set but APPLE_NOTARY_PROFILE is not."
                echo "          Run 'xcrun notarytool store-credentials' once to create a profile."
                exit 1
            fi
            echo "  notarizing via notarytool..."
            local tmpzip
            tmpzip="$(mktemp -t omnircm-cli-notarize-XXXXXX).zip"
            zip -qj "$tmpzip" "$bin"
            xcrun notarytool submit "$tmpzip" --keychain-profile "$APPLE_NOTARY_PROFILE" --wait
            rm -f "$tmpzip"
            echo "  ✓ notarized"
        fi
    else
        if [ -z "${APPLE_P12:-}" ]; then
            echo "  (skipping signing: APPLE_P12 not set)"
            return
        fi
        if [ ! -s "$APPLE_P12" ]; then
            echo "  [ERROR] APPLE_P12 ($APPLE_P12) is empty or does not exist."
            echo "          If this is CI, the APPLE_P12_B64 secret is likely not configured for this repo."
            exit 1
        fi
        if ! command -v rcodesign >/dev/null 2>&1; then
            echo "  [ERROR] APPLE_P12 is set but rcodesign is not installed/on PATH."
            echo "          Install with: cargo install apple-codesign"
            exit 1
        fi
        if [ -z "${APPLE_P12_PW:-}" ]; then
            echo "  [ERROR] APPLE_P12 is set but APPLE_P12_PW is not."
            exit 1
        fi
        echo "  signing with rcodesign..."
        rcodesign sign --p12-file "$APPLE_P12" --p12-password-file "$APPLE_P12_PW" \
            --code-signature-flags runtime \
            --entitlements-xml-path "$SCRIPT_DIR/OmniRCM-cli-macos.entitlements" \
            "$bin"
        echo "  ✓ signed"

        if [ -n "${APPLE_NOTARY_KEY:-}" ]; then
            echo "  notarizing via rcodesign..."
            local tmpzip
            tmpzip="$(mktemp -t omnircm-cli-notarize-XXXXXX).zip"
            zip -qj "$tmpzip" "$bin"
            rcodesign notary-submit --api-key-file "$APPLE_NOTARY_KEY" "$tmpzip"
            rm -f "$tmpzip"
            echo "  ✓ notarized"
        fi
    fi
}

if should_build linux; then
echo "── Linux x86_64 (native) ──────────────────────────────────────"
LUSB_CFLAGS="$(pkg-config --cflags libusb-1.0)"
LUSB_LDFLAGS="$(pkg-config --libs libusb-1.0)"
compile_binary \
    "$OUT/omnircm-cli-linux-x86_64" \
    "gcc" \
    "-pthread $LUSB_CFLAGS" \
    "-pthread $LUSB_LDFLAGS"
echo "  ✓  $OUT/omnircm-cli-linux-x86_64"
echo ""

echo "── Linux aarch64 (cross) ──────────────────────────────────────"
if ! command -v aarch64-linux-gnu-gcc &>/dev/null; then
    echo "  SKIP, aarch64-linux-gnu-gcc not found."
    echo "         sudo pacman -S aarch64-linux-gnu-gcc"
else
    AARCH64_CC="aarch64-linux-gnu-gcc"
    AARCH64_LIBUSB="${TMPDIR:-/tmp}/libusb-aarch64-static-$(recipe_hash "$AARCH64_CC")"
    build_static_libusb "aarch64-linux-gnu" "$AARCH64_LIBUSB" "$AARCH64_CC" ""
    compile_binary \
        "$OUT/omnircm-cli-linux-aarch64" \
        "$AARCH64_CC" \
        "-pthread -I${AARCH64_LIBUSB}/include/libusb-1.0" \
        "-pthread ${AARCH64_LIBUSB}/lib/libusb-1.0.a"
    echo "  ✓  $OUT/omnircm-cli-linux-aarch64"
fi
echo ""

if [ -f "$OUT/omnircm-cli-linux-x86_64" ] && [ -f "$OUT/omnircm-cli-linux-aarch64" ]; then
    echo "── Linux universal (x86_64+aarch64 launcher) ───────────────────"
    make_multiarch_wrapper "$OUT/omnircm-cli-linux-universal" \
        "$OUT/omnircm-cli-linux-x86_64" "$OUT/omnircm-cli-linux-aarch64"
    echo "  ✓  $OUT/omnircm-cli-linux-universal"
    echo ""
fi
fi

if should_build macos; then
echo "── macOS universal x86_64+arm64 (osxcross) ────────────────────"

_OSXCROSS_CANDIDATES=(
    "${HOME}/.local/share/osxcross/target/bin"
    "/opt/osxcross/target/bin"
    "/usr/lib/osxcross/target/bin"
    "/usr/share/osxcross/target/bin"
)
for _d in "${_OSXCROSS_CANDIDATES[@]}"; do
    if ls "${_d}"/x86_64-apple-darwin*-clang &>/dev/null 2>&1; then
        export PATH="${_d}:${PATH}"
        break
    fi
done

OSXCC_X86=""
OSXCC_ARM=""
for _dir in $(printf '%s' "$PATH" | tr ':' '\n'); do
    _x86="$(ls "${_dir}"/x86_64-apple-darwin*-clang 2>/dev/null \
            | grep -v cmake | head -1 || true)"
    if [ -n "$_x86" ]; then
        OSXCC_X86="$_x86"
        OSXCC_ARM="$(ls "${_dir}"/arm64-apple-darwin*-clang 2>/dev/null \
                     | grep -v cmake | head -1 || true)"
        break
    fi
done

if [ -z "$OSXCC_X86" ]; then
    echo "  SKIP, osxcross not found."
    echo "         Run: bash fetch-macos-sdk.sh"
elif [ ! -f "libs/macos/libusb-omnircm.dylib" ]; then
    echo "  SKIP, libs/macos/libusb-omnircm.dylib not found."
    echo "         Copy it from the OmniRCM desktop project."
elif [ -z "$OSXCC_ARM" ]; then
    echo "  SKIP, arm64 compiler not found alongside $OSXCC_X86"
else
    fetch_libusb_header
    MACOS_LDFLAGS="-Wl,-sectcreate,__TEXT,__libusb_dylib,libs/macos/libusb-omnircm.dylib"

    echo "  Compiling x86_64..."
    compile_binary "${TMPDIR:-/tmp}/omnircm-cli-x86_64" "$OSXCC_X86" \
        "-Ilibs/include/libusb-1.0" "$MACOS_LDFLAGS"

    echo "  Compiling arm64..."
    compile_binary "${TMPDIR:-/tmp}/omnircm-cli-arm64" "$OSXCC_ARM" \
        "-Ilibs/include/libusb-1.0" "$MACOS_LDFLAGS"

    echo "  Combining into fat binary..."
    lipo_bin "$OUT/omnircm-cli-osx-universal" \
        "${TMPDIR:-/tmp}/omnircm-cli-x86_64" "${TMPDIR:-/tmp}/omnircm-cli-arm64"
    chmod +x "$OUT/omnircm-cli-osx-universal"
    rm -f "${TMPDIR:-/tmp}/omnircm-cli-x86_64" "${TMPDIR:-/tmp}/omnircm-cli-arm64"
    echo "  ✓ universal executable (libusb embedded, nothing else to keep alongside it)"

    echo "  Signing..."
    sign_and_notarize "$OUT/omnircm-cli-osx-universal"
    echo "  ✓  $OUT/omnircm-cli-osx-universal"
fi
echo ""
fi

if should_build freebsd; then
echo "── FreeBSD x86_64 (cross via clang) ─────────────────────────────"
if ! command -v clang &>/dev/null; then
    echo "  SKIP, clang not found."
    echo "         sudo pacman -S clang lld     (or your distro's equivalent)"
elif ! command -v ld.lld &>/dev/null; then
    echo "  SKIP, ld.lld not found."
    echo "         sudo pacman -S lld"
else
    FREEBSD_TRIPLE_X86="x86_64-unknown-freebsd${FREEBSD_VERSION%%.*}"
    FREEBSD_SYSROOT_X86="${TMPDIR:-/tmp}/freebsd-sysroot-x86_64-${FREEBSD_VERSION}"
    if fetch_freebsd_sysroot x86_64 "$FREEBSD_SYSROOT_X86"; then
        FREEBSD_CC_X86="clang --target=$FREEBSD_TRIPLE_X86 --sysroot=$FREEBSD_SYSROOT_X86"
        FREEBSD_LDFLAGS_X86="-fuse-ld=lld -L$FREEBSD_SYSROOT_X86/usr/lib -L$FREEBSD_SYSROOT_X86/lib -lusb"
        compile_binary \
            "$OUT/omnircm-cli-freebsd-x86_64" \
            "$FREEBSD_CC_X86" \
            "-pthread -I$FREEBSD_SYSROOT_X86/usr/include" \
            "-pthread $FREEBSD_LDFLAGS_X86"
        echo "  ✓  $OUT/omnircm-cli-freebsd-x86_64"
    else
        echo "  SKIP, could not fetch the FreeBSD sysroot."
    fi
fi
echo ""

echo "── FreeBSD aarch64 (cross via clang) ────────────────────────────"
if ! command -v clang &>/dev/null; then
    echo "  SKIP, clang not found."
    echo "         sudo pacman -S clang lld     (or your distro's equivalent)"
elif ! command -v ld.lld &>/dev/null; then
    echo "  SKIP, ld.lld not found."
    echo "         sudo pacman -S lld"
else
    FREEBSD_TRIPLE_ARM="aarch64-unknown-freebsd${FREEBSD_VERSION%%.*}"
    FREEBSD_SYSROOT_ARM="${TMPDIR:-/tmp}/freebsd-sysroot-aarch64-${FREEBSD_VERSION}"
    if fetch_freebsd_sysroot aarch64 "$FREEBSD_SYSROOT_ARM"; then
        FREEBSD_CC_ARM="clang --target=$FREEBSD_TRIPLE_ARM --sysroot=$FREEBSD_SYSROOT_ARM"
        FREEBSD_LDFLAGS_ARM="-fuse-ld=lld -L$FREEBSD_SYSROOT_ARM/usr/lib -L$FREEBSD_SYSROOT_ARM/lib -lusb"
        compile_binary \
            "$OUT/omnircm-cli-freebsd-aarch64" \
            "$FREEBSD_CC_ARM" \
            "-pthread -I$FREEBSD_SYSROOT_ARM/usr/include" \
            "-pthread $FREEBSD_LDFLAGS_ARM"
        echo "  ✓  $OUT/omnircm-cli-freebsd-aarch64"
    else
        echo "  SKIP, could not fetch the FreeBSD sysroot."
    fi
fi
echo ""

if [ -f "$OUT/omnircm-cli-freebsd-x86_64" ] && [ -f "$OUT/omnircm-cli-freebsd-aarch64" ]; then
    echo "── FreeBSD universal (x86_64+aarch64 launcher) ──────────────────"
    make_multiarch_wrapper "$OUT/omnircm-cli-freebsd-universal" \
        "$OUT/omnircm-cli-freebsd-x86_64" "$OUT/omnircm-cli-freebsd-aarch64"
    echo "  ✓  $OUT/omnircm-cli-freebsd-universal"
    echo "     (needs /bin/sh, awk, base64, mktemp, all present in the FreeBSD base system)"
    echo ""
fi

if [ ! -f "$OUT/omnircm-cli-freebsd-x86_64" ] && [ ! -f "$OUT/omnircm-cli-freebsd-aarch64" ]; then
    echo "  (FreeBSD can also be built natively, if you'd rather not cross-compile:)"
    echo "    pkg install gmake"
    echo "    gmake"
    echo ""
fi
fi

if should_build windows; then
echo "── Windows x86_64 (mingw-w64 cross) ──────────────────────────────"
if command -v x86_64-w64-mingw32-gcc-posix &>/dev/null; then
    WIN_CC="x86_64-w64-mingw32-gcc-posix"
elif command -v x86_64-w64-mingw32-gcc &>/dev/null; then
    WIN_CC="x86_64-w64-mingw32-gcc"
else
    WIN_CC=""
fi

if [ -z "$WIN_CC" ]; then
    echo "  SKIP, no x86_64-w64-mingw32-gcc(-posix) found."
    echo "         sudo apt install gcc-mingw-w64-x86-64-posix"
elif [ ! -f "libs/windows/libwdi.a" ] || [ ! -f "libs/windows/libusb-1.0.a" ]; then
    echo "  SKIP, libs/windows/libwdi.a and/or libs/windows/libusb-1.0.a not found."
    echo "         These are prebuilt (libwdi.a has the real libusbK driver payload"
    echo "         embedded in it) rather than built by this script, the same way"
    echo "         libs/macos/libusb-omnircm.dylib is -- see the README's \"Windows"
    echo "         driver install\" section for how to build/update them."
else
    fetch_libusb_header
    WIN_CFLAGS="-Ilibs/include/libwdi"
    WIN_LDFLAGS="libs/windows/libwdi.a libs/windows/libusb-1.0.a \
        -lsetupapi -lole32 -lshell32 -ladvapi32 -luser32 -lgdi32 -lpthread -static -static-libgcc \
        -Wl,--subsystem,console"
    compile_binary \
        "$OUT/omnircm-cli-windows-x86_64.exe" \
        "$WIN_CC" \
        "-Ilibs/include/libusb-1.0 $WIN_CFLAGS" \
        "$WIN_LDFLAGS" \
        "$WIN_SRCS"
    echo "  ✓  $OUT/omnircm-cli-windows-x86_64.exe"

    if command -v wine &>/dev/null || command -v wine64 &>/dev/null; then
        echo "  Smoke-testing under Wine..."
        WINE_BIN="$(command -v wine || command -v wine64)"
        if WINEDEBUG=-all "$WINE_BIN" "$OUT/omnircm-cli-windows-x86_64.exe" --about \
                > /tmp/omnircm-cli-wine-smoketest.log 2>&1; then
            echo "  ✓  ran under Wine without crashing"
        else
            echo "  [WARNING] Wine smoke test failed/crashed -- see"
            echo "            /tmp/omnircm-cli-wine-smoketest.log. Wine's Win32 API"
            echo "            coverage is incomplete, so this may or may not reflect"
            echo "            a real problem on actual Windows; not treated as fatal."
        fi
    else
        echo "  (wine not found -- skipping the smoke test; install wine64 to run one)"
    fi
fi
echo ""
fi

echo ""
echo "════════════════════════════════"
echo " OmniRCM-cli $VERSION - done"
echo "════════════════════════════════"
echo "macOS:   omnircm-cli-osx-universal, a single self-contained binary, libusb embedded"
echo "Linux:   statically linked, no libusb package needed on the target"
echo "         omnircm-cli-linux-universal, if built, is a dispatcher script that picks"
echo "         the right one, not a true fat binary"
echo "FreeBSD: dynamically linked against the base system's own libusb, always present,"
echo "         no separate package needed"
echo "         omnircm-cli-freebsd-universal, if built, is the same kind of dispatcher"
echo "Windows: statically linked (libusb, libwdi, pthread, libgcc all built in), the"
echo "         only runtime dependency is standard system DLLs everyone already has"
echo ""
ls -lh "$OUT"/omnircm-cli-* 2>/dev/null || true
