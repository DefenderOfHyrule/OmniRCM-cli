# OmniRCM-cli

**OmniRCM-cli** is a C99 based terminal payload injector for the Nintendo Switch that supports Linux, macOS, FreeBSD and Windows.

It is a from-scratch reimplementation of the [OmniRCM](https://github.com/DefenderOfHyrule/OmniRCM) desktop app, for when you would rather have the same tool in a terminal than in a GUI. It aims to stay at feature parity with the desktop app wherever a terminal reasonably allows.

## Downloading OmniRCM-cli

You can download the latest release of OmniRCM-cli for your operating system from the [releases](https://github.com/DefenderOfHyrule/OmniRCM-cli/releases/latest) page, refer to the table below for the platform-specific release naming scheme.

| Platform                 | Release name                     |
|--------------------------|----------------------------------|
| Windows x64              | `omnircm-cli-windows-x86_64.exe` |
| Linux (x64, arm64)       | `omnircm-cli-linux-universal`    |
| macOS (x64, arm64)       | `omnircm-cli-osx-universal`      |
| FreeBSD (x64, arm64)     | `omnircm-cli-freebsd-universal`  |

> The Linux and FreeBSD releases are a single self-extracting file that picks the right build for your architecture. If you would rather not have that indirection, you can build the plain per-architecture binaries yourself, see [Building from source](#building-from-source).

In the rest of this document `omnircm-cli` stands for whatever you named the file you downloaded.

## Using OmniRCM-cli

Follow the [Platform-specific setup](#platform-specific-setup) below for your operating system. Once done, follow the instructions below:

1. [Put your switch in RCM](https://switch.hacks.guide/user_guide/rcm/entering_rcm),
1. Plug your Switch into your computer via USB,
1. Run `omnircm-cli` from a terminal,
1. Press `U` to fetch the provided remote payloads, or press `P` to set the path of your own custom payload (`.bin` file),
1. Press `Enter` to inject the selected payload.

OmniRCM-cli should now show the injection result in its log.

### Keybindings

| Key     | Action                                                                  |
|---------|-------------------------------------------------------------------------|
| `Enter` | Inject the selected payload                                             |
| `1`–`9` | Select a payload from the list                                          |
| `C`     | Select the custom payload slot                                          |
| `P`     | Set the custom payload path                                             |
| `+`     | Save the current custom path as a favorite                              |
| `O`     | Payload sources (add/remove GitHub repos to fetch from)                 |
| `U`     | Fetch/update all payloads                                               |
| `A`     | Toggle auto-inject on device connect                                    |
| `S`     | Settings (favorites, launch on boot)                                    |
| `X`     | Install the device access rule or driver (shown only if it is missing)  |
| `E`     | Apply the [EHCI patch](#usb-20-ports-ehci) (Linux, shown only if needed)|
| `L`     | Clear the log                                                           |
| `?`     | About                                                                   |
| `Q`     | Quit/cancel                                                             |

### Command line options

| Command                       | What it does                                                                         |
|-------------------------------|--------------------------------------------------------------------------------------|
| `omnircm-cli`                 | Open the interactive interface                                                       |
| `omnircm-cli payload.bin`     | Inject a single payload right away and exit                                          |
| `omnircm-cli --daemon`        | Run headless: wait for an RCM device, inject the selected payload, repeat            |
| `omnircm-cli --install-perms` | Non-interactive version of `X`                                                       |
| `omnircm-cli --fix-ehci`      | Non-interactive version of `E`                                                       |
| `omnircm-cli --about`         | Print the version and credits                                                        |

## Platform-specific setup

### Windows

For Windows, you will need to install the libusbK driver for the APX device to be detected. Windows does not ship one, which is the same story as for every other RCM tool. To do this, follow the instructions below:

1. [Put your switch in RCM](https://switch.hacks.guide/user_guide/rcm/entering_rcm),
1. Plug your Switch into your PC via USB,
1. Open a terminal and run `omnircm-cli-windows-x86_64.exe`,
1. Press `X` (it is shown while a Switch is connected without the driver),
1. Press `Yes` on the UAC (admin) prompt that appears,
1. Unplug your Switch and plug it back in (still in RCM) so Windows binds the new driver.

You can also run `omnircm-cli-windows-x86_64.exe --install-perms` instead of pressing `X`, it shows the same UAC prompt.

Once you've done this, you can continue with [Using OmniRCM-cli](#using-omnircm-cli).

### Linux (x64 & arm64)

For Linux, you will likely want to set up root-less payload injection. To do this, follow the instructions below:

1. [Put your switch in RCM](https://switch.hacks.guide/user_guide/rcm/entering_rcm),
1. Plug your Switch into your PC via USB,
1. Run `omnircm-cli` from a terminal,
    > You'll need to make the file executable first: `chmod +x /path/to/omnircm-cli-linux-universal` (replacing /path/to with the actual path to the file).
1. Press `X` (it is shown while the udev rule is not installed),
1. Fill in your password in the prompt that appears (OmniRCM-cli uses `sudo`, or falls back to `su` if `sudo` is not installed),
1. Log out and back in. On some distributions (notably, Fedora) require a full reboot for group membership to take effect.

You can also run `omnircm-cli --install-perms` instead of pressing `X`, or skip all of this and run OmniRCM-cli as root.

If you would rather install the udev rule by hand, run the following commands from the root of the repository, then log out and back in:

```bash
sudo cp 99-switch-rcm.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
sudo udevadm trigger
sudo usermod -aG plugdev $USER
```

If injection keeps failing on a USB 2.0 port, see [USB 2.0 ports (EHCI)](#usb-20-ports-ehci).

Once you've done this, you can continue with [Using OmniRCM-cli](#using-omnircm-cli).

### macOS (x64 & arm64)

For macOS, there is nothing to set up: the libusb build the desktop app ships (`libs/macos/libusb-omnircm.dylib`) is embedded in the binary, so there is no driver, no `brew install libusb` and no permissions to configure.

1. [Put your switch in RCM](https://switch.hacks.guide/user_guide/rcm/entering_rcm),
1. Plug your Switch into your mac via USB,
1. Run `omnircm-cli` from a terminal,
    > You'll need to make the file executable first: `chmod +x /path/to/omnircm-cli-osx-universal` (replacing /path/to with the actual path to the file).

Once you've done this, you can continue with [Using OmniRCM-cli](#using-omnircm-cli).

### FreeBSD (x64 & arm64)

For FreeBSD, USB access needs either root or a one-time `devd` rule. To set up the rule, follow the instructions below:

1. [Put your switch in RCM](https://switch.hacks.guide/user_guide/rcm/entering_rcm),
1. Plug your Switch into your PC via USB,
1. Run `omnircm-cli` from a terminal,
1. Press `X` (it is shown while the `devd` rule is not installed),
1. Fill in the root password in the prompt that appears (the FreeBSD base system does not include `sudo`, so OmniRCM-cli uses `su`).

You can also run `omnircm-cli --install-perms` instead of pressing `X`.

Once you've done this, you can continue with [Using OmniRCM-cli](#using-omnircm-cli).

## Payloads

Three payloads are fetched automatically from their upstream GitHub releases: [hekate](https://github.com/CTCaer/hekate), [fusée](https://github.com/Atmosphere-NX/Atmosphere) and [TegraExplorer](https://github.com/suchmememanyskill/TegraExplorer). Press `U` to check for and download the latest versions.

To add your own sources, press `O`. Any GitHub repository whose latest release has a matching asset (a raw `.bin`, or a `.zip` with a `.bin` inside it) can be fetched the same way.

## Launch on boot

`omnircm-cli --daemon` runs a headless loop: it waits for an RCM device and injects the currently selected payload (from `settings.json`), over and over. This only does anything if auto-inject is turned on (`A`) and a payload is selected.

To have it start at login, press `B` in the settings screen (`S`). This installs a per-user autostart entry that runs `omnircm-cli --daemon`, the terminal equivalent of the desktop app's "Launch on boot" + "start minimized" combination:

| Platform | Autostart entry               |
|----------|-------------------------------|
| Linux    | XDG autostart `.desktop` file |
| macOS    | `LaunchAgent`                 |
| Windows  | Scheduled Task, runs hidden   |

On Windows, registering the task needs a one-time UAC prompt, the same as installing the driver. After that it starts at every login with no console window at all, and puts a small icon in the system tray instead. Double-click the icon (or right-click, then **Open OmniRCM-cli**) to open the TUI in its own window; the background daemon pauses while the TUI is open and picks up your changed settings when you close it. **Quit** stops the daemon.

Launch on boot is not available on FreeBSD, everything else works the same.

## USB 2.0 ports (EHCI)

The last step of an injection needs a control transfer of about 28KB, but the Linux EHCI driver (used for USB 2.0-only controllers and ports) caps control transfers at 16KB, so injection reliably fails there. If OmniRCM-cli detects an RCM device behind an EHCI controller, it says so in the log and shows an `[E]` hint in the footer.

The simplest fix is to use a USB 3.0 port instead. If that is not an option, follow the instructions below:

1. Make sure you have root, the kernel headers for your running kernel, and Secure Boot disabled (unsigned modules cannot load otherwise),
1. Press `E` in OmniRCM-cli, or run `omnircm-cli --fix-ehci`.

This builds and loads a small out-of-tree kernel module that patches `ehci_urb_enqueue` in memory, raising the limit to 128KB. The patch is **not** persistent: it resets on reboot or when the `ehci-hcd` module is reloaded, so you will need to apply it again if you keep using that port. Applying it when it is already active is safe, OmniRCM-cli will just tell you it is already patched.

## Configuration

Settings, favorites, payload sources and the payload cache live in the following folder:

| Platform | Folder                                                                         |
|----------|--------------------------------------------------------------------------------|
| Linux    | `$XDG_CONFIG_HOME/omnircm-cli` (usually `~/.config/omnircm-cli`)               |
| macOS    | `~/Library/Application Support/omnircm-cli`                                    |
| FreeBSD  | `~/.config/omnircm-cli`                                                        |
| Windows  | `%APPDATA%\omnircm-cli`                                                        |

This is deliberately not the desktop app's `omnircm` folder: the two use incompatible `settings.json` formats, so sharing a folder would let them overwrite each other's settings.

### Update checks

Update checks are off by default. If you publish your own builds, set `"update_repo": "yourname/your-repo"` in `settings.json` and OmniRCM-cli will compare that repository's latest GitHub release against its own version on startup, and note the result in the log and the About screen. Left blank, no network request is made for this.

## Building from source

Requires a C compiler and `make`. On Linux you also need the libusb headers (`sudo apt install libusb-1.0-0-dev`, or your distribution's equivalent). macOS and Windows builds bundle everything they need, and FreeBSD uses the libusb that ships with its base system (use `gmake` there). Run the command below in a terminal window from the root of the repository:
```bash
make
```

This builds `./omnircm-cli`. Run `make clean` to remove the build artifacts.

To build releases for every platform your machine can produce, run the command below instead:
```bash
bash build-releases.sh
```

Releases will be written to the `releases` folder in the root of the repository, which is wiped clean on every run. Targets your machine cannot build are skipped, with the reason printed. Refer to the table below for what each target needs:

| Target                      | What's needed                                                                         | Runs on                                          |
|-----------------------------|---------------------------------------------------------------------------------------|--------------------------------------------------|
| Linux x86_64                | `libusb-1.0-0-dev` (or equivalent)                                                    | Any Linux                                        |
| Linux aarch64               | `aarch64-linux-gnu-gcc`                                                               | Any Linux (cross)                                |
| Linux universal             | Both of the above                                                                     | Any Linux                                        |
| macOS universal (x64+arm64) | Run `bash fetch-macos-sdk.sh` once (osxcross)                                         | Any Linux (cross), or natively on a Mac          |
| FreeBSD x86_64/aarch64      | `clang` + `lld`                                                                       | Any Linux (cross), or natively on FreeBSD        |
| FreeBSD universal           | Both FreeBSD builds above                                                             | Any Linux (cross), or natively on FreeBSD        |
| Windows x86_64              | `gcc-mingw-w64-x86-64` (posix-threading variant) + `libs/windows/*.a`                 | Any Linux (cross), or natively via MSYS2/MinGW   |

A few notes on the build:

- The "universal" Linux and FreeBSD builds are small self-extracting dispatcher scripts, not true fat binaries (ELF has no multi-architecture container like Mach-O). `uname -m` decides which embedded build runs.
- FreeBSD builds are cross-compiled with plain `clang` + `lld` against a FreeBSD sysroot, which is fetched automatically the first time you build a FreeBSD target. They target FreeBSD 15.1 by default, override this with `FREEBSD_VERSION=14.5 bash build-releases.sh`. The result links dynamically against the base system's own `/usr/lib/libusb.so`, so there is nothing to install on the target.
- If a FreeBSD build does not detect your Switch, run `usbconfig` while it is plugged in and in RCM mode. It should list the device (VID `0x0955`, PID `0x7321`), which tells you whether the kernel sees it at all.
- The version is parsed from `include/version.h`, override it with `OMNIRCM_CLI_VERSION=1.2.0 bash build-releases.sh`.
- If `wine` is installed, the Windows build gets an automatic smoke test. It is not a perfect stand-in for Windows, so the driver installation itself can only really be tested on real Windows.

Like the desktop app, `build-releases.sh` can sign and notarize the macOS build, including from a Linux host through [`rcodesign`](https://github.com/indygreg/apple-platform-rs). This is off unless you set one of the following variables:

| Variable                     | What it does                                                                                               |
|------------------------------|------------------------------------------------------------------------------------------------------------|
| `APPLE_SIGN_ID`              | (On a real Mac) `codesign` identity to sign with                                                           |
| `APPLE_P12`/`APPLE_P12_PW`   | Sign from any host (including Linux) via `rcodesign`, using a `.p12` certificate + a file with its password |
| `APPLE_NOTARY_KEY`           | App Store Connect API key file, notarizes after signing                                                    |
| `APPLE_NOTARY_PROFILE`       | (On a real Mac) `notarytool` keychain profile, used instead of `APPLE_NOTARY_KEY`                          |

### Windows driver install

The desktop app builds a separate `omnircm-wdi.dll` for its C# code to call into. OmniRCM-cli is already C, so it links [libwdi](https://github.com/pbatard/libwdi) directly (`src/wdi_install.c` + the `_WIN32` branch of `src/perms_install.c`), and elevates through a UAC prompt since there is no password to pipe on Windows.

libwdi needs to be built with a copy of the [libusbK](https://github.com/mcuee/libusbk) driver files embedded in it, and those are a separate third-party redistributable. So instead of re-fetching and rebuilding them on every build (CI included), `libs/windows/libwdi.a` and `libs/windows/libusb-1.0.a` are checked in prebuilt, the same way `libs/macos/libusb-omnircm.dylib` is.

<details>
<summary>Rebuilding the bundled Windows libraries</summary>

```bash
# 1. libwdi, with the real libusbK driver embedded
curl -sfL -o libusbK-bin.7z \
  https://github.com/mcuee/libusbk/releases/download/V3.1.0.0/libusbK-3.1.0.0-bin.7z
7z x -olibusbK-bin libusbK-bin.7z
LIBUSBK_BIN="$PWD/libusbK-bin/libusbK-3.1.0.0-bin/bin"
for arch in amd64 x86; do
  cp "$LIBUSBK_BIN/sys/$arch/WdfCoInstaller01009.dll" \
     "$LIBUSBK_BIN/sys/$arch/WdfCoInstaller1009.dll"
done

git clone --depth 1 <the OmniRCM desktop repo> /tmp/omnircm-desktop
cd /tmp/omnircm-desktop/libs/libwdi
./configure --host=x86_64-w64-mingw32 --disable-32bit --with-wdfver=1009 \
  --with-libusbk="$LIBUSBK_BIN" CC=x86_64-w64-mingw32-gcc-posix
make -j"$(nproc)"
cp libwdi/.libs/libwdi.a <this repo>/libs/windows/libwdi.a
cp libwdi/libwdi.h <this repo>/libs/include/libwdi/libwdi.h

# 2. libusb, for the Windows/WinUSB backend
curl -sfL -o libusb.tar.bz2 \
  https://github.com/libusb/libusb/releases/download/v1.0.27/libusb-1.0.27.tar.bz2
tar xf libusb.tar.bz2 && cd libusb-1.0.27
./configure --host=x86_64-w64-mingw32 CC=x86_64-w64-mingw32-gcc-posix \
  --disable-shared --enable-static --prefix="$PWD/install"
make -j"$(nproc)" && make install
cp install/lib/libusb-1.0.a <this repo>/libs/windows/libusb-1.0.a
```

Use the **posix**-threading MinGW compiler (`x86_64-w64-mingw32-gcc-posix`, from `gcc-mingw-w64-x86-64-posix` on Debian/Ubuntu) by its full name. Only that variant provides a real `-lpthread`, which `tui.c` needs, and the unsuffixed `x86_64-w64-mingw32-gcc` is just an `update-alternatives` symlink that CI does not always set up. `build-releases.sh` already prefers the posix one.

</details>

With those two files in place, `bash build-releases.sh` (or simply `make` from an MSYS2/MinGW shell) produces a single statically-linked `omnircm-cli-windows-x86_64.exe`, with no DLLs included alongside it.

## Credits

Based on [OmniRCM](https://github.com/DefenderOfHyrule/OmniRCM) (desktop) by DefenderOfHyrule, [TegraRcmSmash](https://github.com/rajkosto/TegraRcmSmash) by rajkosto, [JTegraNX](https://github.com/dylwedma11748/JTegraNX) by dylwedma11748, and [CrystalRCM](https://github.com/prayerie/CrystalRCM) by prayerie.
