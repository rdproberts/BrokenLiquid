# Installing BrokenLiquid

> The first release is being prepared. The links and commands below work from then on; until then you
> can [build it yourself](BUILDING.md).

## Windows

**1. [Download BrokenLiquid-Setup.exe](https://github.com/rdproberts/BrokenLiquid/releases/latest/download/BrokenLiquid-Setup.exe)**
(one file, about 35 MB; nothing else to find or fetch).

For Windows on ARM64 choose `BrokenLiquid-arm64-Setup.exe` or the portable ZIP ending in
`-arm64-portable.zip`. The standard installer and winget manifest are for x86-64.

**2. Open it** from your Downloads folder and click through. No administrator password is needed.

**3. Start BrokenLiquid** from the last page of the installer, or from the Start menu.

If Windows shows a blue box saying *Windows protected your PC*: it does that for programs few people
have downloaded yet. Click **More info**, then **Run anyway**.

It needs Windows 10 (version 1809 or newer) or Windows 11, 64-bit, and a graphics card from the last ten years
or so (OpenGL 3.3). To remove it again: Windows Settings > Apps > BrokenLiquid > Uninstall. Your parts,
assemblies and drawings stay.

Once the release is in the winget catalogue, `winget install --id BrokenLiquid.BrokenLiquid -e`
runs the same Windows installer.

Prefer not to install anything? The *portable* ZIP on the
[releases page](https://github.com/rdproberts/BrokenLiquid/releases) can be unpacked anywhere, a USB
stick included, and keeps its settings beside it.

## Linux

For x86-64 or ARM64: Ubuntu 24.04, Debian 13, Fedora 40 or newer. Download one file from
the [releases page](https://github.com/rdproberts/BrokenLiquid/releases) and run the matching command
in its folder. Use the actual version in place of `1.0.0`.

| Download | Install or start |
| --- | --- |
| Debian or Ubuntu | `sudo apt install ./brokenliquid_1.0.0-1_amd64.deb` |
| Fedora | `sudo dnf install ./brokenliquid-1.0.0-1.x86_64.rpm` |
| Flatpak with the Freedesktop 25.08 runtime | `flatpak install --user ./BrokenLiquid-1.0.0-x86_64.flatpak` |
| AppImage | `chmod +x BrokenLiquid-x86_64.AppImage && ./BrokenLiquid-x86_64.AppImage` |
| Portable archive | Unpack the `.tar.gz` anywhere and run `./install.sh` inside it to add the menu entry. |

The commands above show x86-64. On ARM64 use `arm64` in place of `amd64` for Debian or Ubuntu,
and `aarch64` in place of `x86_64` for RPM, AppImage and the portable archive. The Flatpak bundle
is available for x86-64.

For the first two, start `brokenliquid` or `blcli` from a terminal. For Flatpak, use
`flatpak run io.github.rdproberts.BrokenLiquid` or add `--command=blcli` after `run`.
Help > Check for Updates checks the release feed. Install a newer package with the same
package manager. The AppImage can update itself. macOS comes later.
