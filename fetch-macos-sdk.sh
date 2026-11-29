#!/usr/bin/env bash

set -euo pipefail

SDK_VERSION="${1:-12.3}"
SDK_TARBALL="MacOSX${SDK_VERSION}.sdk.tar.xz"
OSXCROSS_DIR="${OSXCROSS_DIR:-${HOME}/.local/share/osxcross}"
MIRROR_REPO="joseluisq/macosx-sdks"

echo "──────────────────────────────────────────────"
echo "  osxcross install : ${OSXCROSS_DIR}"
echo "  macOS SDK        : ${SDK_VERSION}"
echo "──────────────────────────────────────────────"
echo ""

check_deps() {
    local missing=()
    for cmd in clang cmake git curl patch python3 xz; do
        command -v "$cmd" &>/dev/null || missing+=("$cmd")
    done
    if [ "${#missing[@]}" -gt 0 ]; then
        echo "ERROR: Missing build tools: ${missing[*]}"
        echo ""
        echo "Install them with:"
        echo "  sudo pacman -S base-devel clang cmake git libxml2 patch python xz zlib"
        exit 1
    fi
}
check_deps

if [ -f "${OSXCROSS_DIR}/build.sh" ]; then
    echo "==> Updating osxcross in ${OSXCROSS_DIR}..."
    (cd "${OSXCROSS_DIR}" && git pull --ff-only 2>&1 | tail -1)
else
    echo "==> Cloning osxcross into ${OSXCROSS_DIR}..."
    mkdir -p "$(dirname "${OSXCROSS_DIR}")"
    git clone --depth 1 https://github.com/tpoechtrager/osxcross.git "${OSXCROSS_DIR}"
fi
echo "✓  osxcross source ready."
echo ""

SDK_DEST="${OSXCROSS_DIR}/tarballs/${SDK_TARBALL}"
mkdir -p "${OSXCROSS_DIR}/tarballs"

if [ -f "${SDK_DEST}" ]; then
    echo "✓  SDK tarball already present, skipping download."
else
    echo "==> Finding ${SDK_TARBALL} on GitHub..."

    DL_URL=""

    API_JSON="$(curl -sf \
        -H "Accept: application/vnd.github+json" \
        "https://api.github.com/repos/${MIRROR_REPO}/releases" 2>/dev/null || true)"

    if [ -n "$API_JSON" ]; then
        DL_URL="$(printf '%s' "$API_JSON" | \
            grep -o "\"browser_download_url\": *\"[^\"]*${SDK_TARBALL}\"" | \
            grep -o 'https://[^"]*' | head -1 || true)"
    fi

    if [ -z "$DL_URL" ]; then
        echo "    (GitHub API unavailable or rate-limited; using direct URL)"
        DL_URL="https://github.com/${MIRROR_REPO}/releases/download/${SDK_VERSION}/${SDK_TARBALL}"
    fi

    echo "==> Downloading ${SDK_TARBALL}..."
    echo "    ${DL_URL}"
    echo ""
    curl -L --progress-bar -o "${SDK_DEST}.tmp" "${DL_URL}"
    echo ""

    if ! file "${SDK_DEST}.tmp" | grep -qiE "XZ compressed|bzip2|gzip|tar"; then
        rm -f "${SDK_DEST}.tmp"
        echo "ERROR: Downloaded file is not a valid archive."
        echo ""
        echo "SDK ${SDK_VERSION} may not exist on this mirror."
        echo "Check available versions at:"
        echo "  https://github.com/${MIRROR_REPO}/releases"
        echo ""
        echo "Then re-run:  bash fetch-macos-sdk.sh <version>"
        exit 1
    fi

    mv "${SDK_DEST}.tmp" "${SDK_DEST}"
    echo "✓  SDK downloaded."
fi
echo ""

TOOLCHAIN_BIN="${OSXCROSS_DIR}/target/bin"
TOOLCHAIN_BUILT=0
ls "${TOOLCHAIN_BIN}"/x86_64-apple-darwin*-clang \
   "${TOOLCHAIN_BIN}"/arm64-apple-darwin*-clang &>/dev/null && TOOLCHAIN_BUILT=1 || true

if [ "${TOOLCHAIN_BUILT}" = "1" ]; then
    echo "✓  Toolchain already built, skipping."
else
    echo "==> Building osxcross toolchain (takes ~3–5 min)..."
    echo "    (requires clang, cmake, patch, python3, libxml2)"
    echo ""
    (cd "${OSXCROSS_DIR}" && UNATTENDED=1 ./build.sh)
    echo ""
    echo "✓  Build complete."
fi

if ! ls "${TOOLCHAIN_BIN}"/x86_64-apple-darwin*-clang &>/dev/null; then
    echo "ERROR: Compilers not found in ${TOOLCHAIN_BIN} after build."
    echo "  Check build output above for errors."
    exit 1
fi

EXAMPLE="$(ls "${TOOLCHAIN_BIN}"/x86_64-apple-darwin*-clang | head -1)"
DARWIN="$(basename "${EXAMPLE}" | sed 's/x86_64-apple-darwin\([0-9]*\).*/\1/')"
echo "    darwin version : ${DARWIN} (macOS SDK ${SDK_VERSION})"
echo ""

PATH_BASH="export PATH=\"${TOOLCHAIN_BIN}:\$PATH\"  # osxcross"
PATH_FISH="fish_add_path \"${TOOLCHAIN_BIN}\"  # osxcross"

echo "==> Updating shell PATH..."
profiles_updated=0

DEFAULT_SHELL="$(getent passwd "$(whoami)" | cut -d: -f7 2>/dev/null || echo "$SHELL")"

if echo "$DEFAULT_SHELL" | grep -q fish; then

    FISH_CONF="${HOME}/.config/fish/config.fish"
    mkdir -p "$(dirname "$FISH_CONF")"
    touch "$FISH_CONF"
    if grep -qF "${TOOLCHAIN_BIN}" "$FISH_CONF" 2>/dev/null; then
        echo "    already in config.fish"
    else
        printf '\n# osxcross (added by fetch-macos-sdk.sh)\n%s\n' \
               "${PATH_FISH}" >> "$FISH_CONF"
        echo "    added  →  ~/.config/fish/config.fish"
        profiles_updated=1
    fi
else

    for profile in \
            "${HOME}/.bashrc" \
            "${HOME}/.bash_profile" \
            "${HOME}/.zshrc" \
            "${HOME}/.profile"; do
        [ -f "$profile" ] || continue
        if grep -qF "${TOOLCHAIN_BIN}" "$profile" 2>/dev/null; then
            echo "    already in $(basename "$profile")"
        else
            printf '\n# osxcross (added by fetch-macos-sdk.sh)\n%s\n' \
                   "${PATH_BASH}" >> "$profile"
            echo "    added  →  $(basename "$profile")"
            profiles_updated=1
        fi
    done
fi

export PATH="${TOOLCHAIN_BIN}:${PATH}"

echo ""
echo "──────────────────────────────────────────────"
echo "✓  All done!"
echo ""
echo "  Compilers available:"
ls "${TOOLCHAIN_BIN}"/x86_64-apple-darwin*-clang \
   "${TOOLCHAIN_BIN}"/arm64-apple-darwin*-clang 2>/dev/null | \
    sed "s|${TOOLCHAIN_BIN}/||" | sed 's/^/    /'
echo ""
if [ "${profiles_updated}" = "1" ]; then
    echo "  PATH was added to your shell config."
    if echo "$DEFAULT_SHELL" | grep -q fish; then
        echo "  Open a new terminal, or run in Fish:"
        echo "    fish_add_path \"${TOOLCHAIN_BIN}\""
    else
        echo "  Open a new terminal, or run:"
        echo "    source ~/.bashrc"
    fi
fi
echo ""
echo "  To build all release binaries:"
echo "    bash build-releases.sh"
echo "──────────────────────────────────────────────"
