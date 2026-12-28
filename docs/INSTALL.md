# Installing BrokenLiquid

> The first release is being prepared. The links and commands below work from then on; until then you
> can [build it yourself](BUILDING.md).

## Windows

**1. [Download BrokenLiquid-Setup.exe](https://github.com/rdproberts/BrokenLiquid/releases/latest/download/BrokenLiquid-Setup.exe)**
(one file, about 40 MB; nothing else to find or fetch).

On a PC with an ARM64 processor it runs through Windows' own emulation; a version made for ARM64 comes
later.

**2. Open it** from your Downloads folder and click through. No administrator password is needed.

**3. Start BrokenLiquid** from the last page of the installer, or from the Start menu.

If Windows shows a blue box saying *Windows protected your PC*: it does that for programs few people
have downloaded yet. Click **More info**, then **Run anyway**.

If the message comes from *Smart App Control* instead, there is no such button. That Windows 11 setting stops
every program that is not signed and not widely known yet, and BrokenLiquid is neither: it does not run on that PC
while the setting is on.

It needs Windows 10 (version 1809 or newer) or Windows 11, 64-bit, and a graphics card from the last ten years
or so (OpenGL 3.3). To remove it again: Windows Settings > Apps > BrokenLiquid > Uninstall. Your parts,
assemblies and drawings stay.

Once the release is in the winget catalogue, `winget install --id BrokenLiquid.BrokenLiquid -e`
runs the same Windows installer.

Prefer not to install anything? The *portable* ZIP on the
[releases page](https://github.com/rdproberts/BrokenLiquid/releases) can be unpacked anywhere, a USB
stick included, and keeps its settings beside it.

## Linux

For x86-64: Ubuntu 24.04, Debian 13, Fedora 40 or newer. Download one file from
the [releases page](https://github.com/rdproberts/BrokenLiquid/releases) and run the matching command
in its folder, with the version you have in place of `0.9.0`.

| Download | Install or start |
| --- | --- |
| Debian or Ubuntu | `sudo apt install ./brokenliquid_0.9.0-1_amd64.deb` |
| Fedora | `sudo dnf install ./brokenliquid-0.9.0-1.x86_64.rpm` |
| Flatpak with the Freedesktop 25.08 runtime | `flatpak install --user ./BrokenLiquid-0.9.0-x86_64.flatpak` |
| AppImage | `chmod +x BrokenLiquid-x86_64.AppImage && ./BrokenLiquid-x86_64.AppImage` |
| Portable archive | Unpack the `.tar.gz` anywhere and run `./install.sh` inside it to add the menu entry. |

For the first two, start `brokenliquid` or `blcli` from a terminal. For Flatpak, use
`flatpak run io.github.rdproberts.BrokenLiquid` or add `--command=blcli` after `run`.
Help > Check for Updates checks the release feed. Install a newer package with the same
package manager. The AppImage can update itself. Versions for ARM64 and for the Mac come later.
