# ScreenMates Revived

*[Italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

> [!WARNING]
> **Your antivirus will probably flag the release zip.** It holds 747 programs from 1996-2011, and many of them
> were advertising "message mates" sent by e-mail: Windows Defender and other scanners flag them **by heuristics**
> (names such as `Wacatac!ml`, `Occamy`, `Kepavll!rfn`, `Misleading:Lodi`), because the originals unpacked
> themselves in memory and installed themselves. The zip holds the programs **already unpacked, without their
> installers**, and our `winmm.dll` blocks what the originals did behind your back: no internet, no e-mail, no
> other programs started, nothing written outside the folder (see [What it fixes](#what-it-fixes)).
>
> Even so, these are old programs of unknown authors. **Download it only if you accept that.** If your antivirus
> deletes files, the mates in them stop working; you can keep the folder by adding it as an exclusion in your
> antivirus, at your own risk. Everything this project adds (launcher, DLL, tools) is built from the source code in
> this repository.

Hundreds of **screen mates**, message mates and desktop jokes of 1996-2011 (CodeHammer, AdTools, ThinkDesktop,
Windows 3.x mates and more) on Windows 10 and 11: characters that walk on your desktop, title bars and taskbar.
No installation, larger on high resolution screens, nothing written to Windows.

![The launcher and some mates](docs/screenshot.png)

## Play

1. Read the warning above. Download `ScreenMates-Revived.zip` from the [releases](../../releases) and unzip it
   anywhere.
2. Run `ScreenMates.exe`, pick a mate (type in the search box to find one) and press **Start** or Enter.

Several mates can run at once. Right click a mate for its own menu (most have Exit); **Stop all** ends every mate
started from the launcher. Many AdTools mates first show an "Installation Notice" (press I agree: nothing is
installed) and a small panel: press Play there.

## What it fixes

Each mate is the unchanged program (AdTools wrappers are unpacked: the program inside, with its resources), next to
our `winmm.dll`, which it loads from its own folder. The DLL:

- draws the mates in per-pixel transparent windows: the originals copied the screen under them, which on Windows
  Vista and later shows boxes of stale screen and trails;
- enlarges them on large screens (the mate sees a smaller screen and its pictures are scaled), crisp or smooth,
  and makes the program DPI aware, so Windows does not blur it; their panels and option windows too;
- redirects everything a mate would write in Windows (registry, `Program Files`, `AppData`, Start menu, temp
  files, its "installation") to `redirected\` and `registry.ini` in its own folder;
- refuses network, e-mail, dial-up hang-ups, other programs and processes, system settings; a mate that copies
  itself to `Program Files` and starts the copy is told it is installed instead;
- plays the Flash mates (2004-2011) with [Ruffle](https://ruffle.rs) instead of the Flash Player, through its own
  Shockwave Flash ActiveX stand-in;
- runs the Windows 3.x mates in [otvdm/winevdm](https://github.com/otya128/winevdm), with their fake transparency
  (copies of the screen) made real, and Windows' error boxes kept away.

## Settings

`ScreenMates.ini` next to the launcher (button **Settings**):

| Key | Values |
| --- | --- |
| `[Display] Scale` | `auto` (default: as large as on a 1024x768 screen of the time; 1.5 at 1080p, 2 at 1440p, 3 at 2160p), or `1` to `8` |
| `[Display] Filter` | `auto` (default: sharp pixels for whole numbers, smooth otherwise), `nearest`, `smooth` |
| `[Flash] GPU` | `0` (default: software drawing), `1` (graphics card; its driver keeps a shader cache in your profile) |
| `[Debug] LogLevel` | `0` no log, `1` setup and problems, `2` everything (`screenmates_log.txt` in the mate's folder) |

A `ScreenMates.ini` in a mate's own folder comes first.

## What is left out

Installers (the GLBS Wise setups, a MOPy Fish setup) and four Windows 3.x programs that crash inside otvdm
(happyhse, pryszcze, copierp, hp). Some content apps (Josie, Flu Tracker, No Boundaries) start, but their content
came from the internet. Other engines of the period (shimeji, Desktop Ponies, Neko...) are not part of this
release.

## Building

Needs Visual Studio 2022 (C++), Python 3 with `pefile` and `Pillow`, 7-Zip, Rust (rustup; the toolchain is pinned
in `ruffle_flash/rust-toolchain.toml`, target `i686-pc-windows-msvc`) and a Java runtime for Ruffle's build.

```
download.sh                                   :: the source archives from archive.org -> sources\
python -I tools\inventory.py                  :: inventory.tsv (reads the archives in memory)
python -I tools\extract.py --family           :: 32-bit mates -> work\<name>\
python -I tools\ne_dump.py                    :: 16-bit mates (see NOTES.md, "16-bit mates")
python -I tools\ne_setup.py                   ::   -> work\w16\<name>\  (packages: tools\ne_pack.py, tools\wise_extract.py)
git clone https://github.com/ruffle-rs/ruffle third_party\ruffle
git -C third_party\ruffle checkout e5f3ecfc && git -C third_party\ruffle apply ..\ruffle.patch
ruffle_flash\build.bat                        :: ruffle_flash.dll
build.bat                                     :: winmm.dll, ScreenMates.exe, deskrun.exe
python -I tools\make_dist.py                  :: work\dist\ScreenMates Revived\ and ScreenMates-Revived.zip
```

otvdm v0.9.0 goes in `third_party\otvdm\otvdm-v0.9.0` (from its [releases](https://github.com/otya128/winevdm/releases)).
`third_party/wgpu-hal-30.0.2` is wgpu-hal with one fix for 32-bit Direct3D 12; `third_party/ruffle.patch` adds
SetVariable/GetVariable to Ruffle's player. Keep `work\` as the only folder your antivirus leaves alone: the tools
never write a program anywhere else.

## Testing

`tools/run_test.ps1` runs a mate contained: on a hidden desktop of its own, with a low-integrity token in a job
object (`tools/deskrun.c`), so nothing shows on the screen and it cannot write outside `work\`;
`tools/check_clean.py` proves afterwards that Windows was not changed. `tools/survey.py` runs every mate that way.
`NOTES.md` has the formats, the engines and the pitfalls.

## License

The code in this repository is under the MIT license (see `LICENSE`). Ruffle (MIT/Apache-2.0), wgpu-hal
(MIT/Apache-2.0) and otvdm (GPL-2.0) keep their own licenses.
The mates and their data belong to their rights holders.

## Support

This project is free. If it is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
