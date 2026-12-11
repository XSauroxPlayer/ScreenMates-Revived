# ScreenMates / MessageMates port: notes

Goal: every CodeHammer / AdTools screen mate (and the other desktop mates of the period) running on Windows 10/11
from a folder, at high resolution, without installing anything or touching the registry. Sister project of
[Felix ScreenMates Revived](https://github.com/XSauroxPlayer/Felix-ScreenMates-Revived), whose `winmm.dll` proxy is the starting point.

## Safety rules for this project

- The sources are archives downloaded from archive.org (`download.sh` → `sources/`). Many of the programs inside
  are flagged by Windows Defender (heuristics: Wacatac!ml, Kepavll!rfn, Occamy, Misleading:Lodi): the AdTools
  wrapper behaves like a dropper/in-memory loader and the MessageMates were self-modifying email attachments.
- Never extract programs to disk for analysis: `tools/inventory.py` and `tools/peek.py` read them in memory
  (zipfile, or one pass of `7z x -so` for rar). Never run them on the user's desktop.
- 7-Zip calls pass `-p` and stdin=DEVNULL: an encrypted archive (Kamcat's `kamikazekat.rar`, password in its
  Russian readme) otherwise waits forever for a password.

## Sources (archive.org)

| Item | Content |
| --- | --- |
| HumorousPrograms / HumorousWindowsApps.zip | ~290 programs: MessageMates, ScreenMates, Flash jokes |
| toonedcom-messagemates / MessageMates.zip | Tooned.com MessageMates, ~450 programs (16 and 32 bit) |
| screenmates-collection-by-bunbunny.com (rar, 962 MB) | 1143 files: CodeHammer mates + many other engines (shimeji, Desktop Ponies, Neko, WinPenguins, Japanese mascots, Touhou pets...) |
| ~40 single items | Felix, Felix II, Twinings, RSPCA fox, Stuart Little, Iron Giant, Eminem, Meow Mix, Simpsons, ... |

## Inventory (`inventory.tsv`)

1623 distinct programs (by sha1) after unwrapping. Engine families:

- **CodeHammer, 32 bit, plain** (`CHsmate`/`ScrMates` window classes, imports winmm): 101 programs, 1998-2001,
  84 different code sections. Felix (`Cats.exe`, 1999-08-20) is one of them. The code differs per mate, so
  per-build address patches do not scale: the DLL must recognise things generically.
- **AdTools wrapper** (`.zexe` section, kernel32-only stub, 340 programs). See below; the inner program is a
  CodeHammer mate (later ones without the `CHsmate` string, with `mmates.ini`).
- **16 bit (NE)**: 328 programs, ~250 CodeHammer. Run by otvdm (see "16-bit mates" below).
- **Other engines**: Flash projectors, Japanese desktop mascots, shimeji (Java), Desktop Ponies (.NET), Neko...
  Many probably already work on Windows 11: check one by one.

## AdTools `.zexe` wrapper

Stub loader (2001.exe: 0x4030f0): reads its own file, then

- DOS header +0x1c: base address, +0x20: size of the VirtualAlloc'd image (0x1000000, image size).
- zlib stream = file[`.zexe` PointerToRawData : DOS+0x28] + fragments chained from DOS+0x2c, each
  `{u32 next file offset (0 = end), u32 length, bytes}`. Stream = u32 program size + zlib data (checksum valid
  once the fragments are joined).
- Decompressed program has FileAlignment = SectionAlignment, so it is a normal PE file; ImageBase 0x1000000.
- Import fixup: a module named `zlib.dll` is redirected to the stub's own `uncompress` (0x403070). Inner programs
  that import `zlib.dll` need one when run standalone.

- The inner program has **no resources**: run in memory by the stub, `GetModuleHandle(NULL)` is the stub, so its
  animations, sounds and dialogs come from the wrapper's `.rsrc`. `inventory.rebuild_zexe` makes the runnable mate:
  inner program + the wrapper's `.rsrc` as a new last section (data entries moved by the RVA delta) + the wrapper's
  overlay (the MessageMates' personal message).

Plan: ship the rebuilt program, never the wrapper (no dropper behaviour, and our IAT hooks work).

## Static verification (done before running anything)

- Authenticode (`tools/sigcheck.py`, signify in `.venv`): 72 signed files, all valid (61 AdTools Inc., 4
  ThinkDesktop, Disney, Microsoft...). Two `Puppy.exe` copies are modified after signing: resources only (Polish
  translation), code identical to the signed copy.
- 723/727 family programs start with the MSVC entry `558bec6aff68`; the other 4 are explained (a 1997 Macromedia
  projector, two 2010-11 ThinkDesktop Felix builds).
- `dont_go_mad.exe` uses CreateRemoteThread/WriteProcessMemory to read the desktop icon positions from Explorer's
  list view (LVM_GETITEMPOSITION needs a buffer in Explorer): refused by our guard and by the containment.

## Containment of test runs (`tools/deskrun.c`)

Hidden desktop (labelled low), low-integrity token without virtualization, job object (kill on close, one process,
UI limits on system parameters, display settings, desktops, exit Windows, clipboard). `work\` is low-labelled
and is the only Defender exclusion. `tools/check_clean.py mark|check` lists files and registry keys changed in the
places a mate could touch; Windows' certificate cache and Adobe's updater (written by other programs all the time)
are listed apart. `tools/probe.c` proves the containment: only writing in `work\` is allowed.
`DESKRUN_DEBUG=1` runs the program under a small debugger (DLL loads, exceptions with module+offset).

## Survey (`tools/survey.py` → `survey.tsv`)

441 mates extracted (`tools/extract.py --family`: 101 plain + 340 rebuilt), 10 s each, contained. Window classes:

| Classes | Mates | Engine |
| --- | --- | --- |
| `EntityClass` (+ `essemm`, `DSMTrail`; later builds add `_<hex>`) | ~290 | AdTools 2000-2003: a launcher panel (Play / Settings), then the mate in `essemm` windows |
| `CHsmate` (+ `trail`, `DTpopmenu`) | 119 | CodeHammer 1998-2000 (Felix) |
| `#32770` "Instructions" dialog first | 10 | CodeHammer, waits for OK |
| `HOTLIST_CLASS` | 2 | AdTools content apps (Harry Potter Time-Turner, Andrex Puppy) |
| `screenmatey` | 2 | ubgirl/ubguy 1999 |
| none in 10 s | ~5 | HildaTurkey, Jack, hilda_sm (timers?), Aladdin (Disney 2005), Josie (self-install) |

Pitfalls found:

- **Exe names**: Windows applies its own compatibility fixes by file name. `disco.exe` gets a shim that keeps our
  `winmm.dll` from loading (and the mate crashes); names with install/setup/update/patch make Windows ask for
  administrator rights. `extract.py safe_exe_name` renames them (disco_mate.exe, Desktop_Pet.exe).
- **Install_Desktop_Pet / Install_Flu_Tracker** are 2004-06 AdTools "Message Mate" on Flash (ShockwaveFlash
  ActiveX): another engine, to do with the Flash ones.
- **No Boundaries** (2002 TV-show content app): after the first run it moves to "section two" (downloaded
  episodes) and crashes without them; `registry.c` never keeps `StartSectionTwo`.
- 2001+ AdTools mates keep data in `%APPDATA%\<name>`, `Program Files\<name>`, a Start Menu group: all redirected
  to `<mate>\redirected\<place>\...` (`system.c`).

## Scaling (`screen.c`)

- Mate windows (`CHsmate`, `screenmatey`, `essemm`, with or without `_<hex>`): layered, logical<->physical
  coordinates, the trail windows (`trail`, `DSMTrail`) stay hidden.
- Panels: every other window class the mate registers (the AdTools launcher, `DTpopmenu`, option windows) and their
  child windows are created at physical size; the game paints into a logical bitmap (BeginPaint/GetDC) that is
  enlarged on EndPaint/ReleaseDC; window regions are scaled; mouse, WM_SIZE/MOVE, hit tests are made logical and
  turned back for DefWindowProc. GetSystemMetrics, ScreenToClient & co. are logical.
- A mate window moved without a new picture is moved after the message (`flush_moves`); its `moved` flag is
  cleared before SetWindowPos, which sends messages to the window and so flushes again.
- Up to 64 panels: Delphi programs (rats) make many hidden utility windows of their own classes.
- `SMATE_SKIP=fn,fn` leaves hooks out (for bisecting a misbehaving mate).

## Flash (`wrapper/src/flash.c` + `ruffle_flash/`)

- The Shockwave Flash ActiveX is ours: IShockwaveFlash (typelib from `flash.idl`, MIDL in CMake) and the OLE
  interfaces an ATL host (`AtlAxWin`) uses; CLSIDFromProgID / LoadRegTypeLib hooked, CoCreateInstance in guard.c.
  Movies play in Ruffle (`ruffle_flash.dll`, Rust, C API `rf_*`), drawn into a DIB in window mode or windowless.
- Software rendering (WARP) unless `[Flash] GPU=1`: on the graphics card the driver writes its shader cache to
  `AppData\LocalLow\NVIDIA\DXCache`. `warp.rs` makes DXGI list only WARP, else wgpu still opens the card.
- wgpu-hal 30.0.2 is vendored (`third_party/wgpu-hal-30.0.2`) with one fix: D3D12 pipeline stream subobjects must
  be aligned to pointer size; 8 broke every pipeline on 32-bit (E_INVALIDARG).
- The control finds its window's data in a window property: the mates overwrite GWLP_USERDATA of their host's
  children (Aladdin did, and our draw got a wrong pointer).
- Events: OnReadyStateChange(4) when the player starts, FSCommand from the movie. FSCommands wait in a queue until
  the Ruffle call returns: Ruffle holds the player while it reports one, and the mates answer at once with
  SetVariable (Time-Turner: deadlock otherwise).
- SetVariable/GetVariable: `Player::set_variable`/`get_variable` added to the vendored Ruffle
  (`third_party/ruffle/core/src/player.rs`, AVM1: a plain name on `_level0`, a path from `_level0`).
  Not done: GotoFrame and the T* methods (logged "not yet").
- `winmm.dll` and `ruffle_flash.dll` go together: the wrapper refuses a Ruffle DLL that lacks a function.
- As Flash does with a local file, the whole movie is preloaded at once (`LoadBehavior::Blocking`) and the first
  frame runs before ReadyState 4. Ruffle's default preloads big movies over several ticks, so My Felix's frame 1
  (`gScreenInfo = undefined; _root.watch("gScreenInfo", ...); stop()`) ran after the host's SetVariable and
  erased it. FSCommands of that first frame, and those the movie sends while taking a SetVariable, go out with
  the next tick: the host first handles the "loaded" message it posts itself, and the ThinkDesktop mates empty
  their command batch after SetVariable returns (an answer added from inside it was lost).
- ScaleMode, AlignMode and SAlign reach the player (`rf_set_scale_mode`, `rf_set_align`). noScale without an
  alignment is aligned top left: the AdTools mates take movie coordinates as window coordinates.
- The movie's trace() and Ruffle's warnings go to the log (traces at level 2).
- Tools: `ruffle_flash/examples/render_frames.rs` (a movie's frames to PNG; RF_SCALE, RF_ALIGN, RF_SET, RF_GET,
  RF_TRACE for Ruffle's own log) and `examples/avm1_dump.rs` (a SWF's ActionScript 1/2 as AVM1 actions, with
  values and function bodies). With SMATE_SHOTS a windowless movie's frames go to `shots\flash_NNNN.bmp`.

## AdTools ICE9 mates (2004-05, e.g. Aladdin Desktop Demo)

- Script: XML resource 100 (zlib), config XML 104, files in XML 101 (`<RESL><RESE><NAME><TYPE><DATA LEN=n>`; some
  types stored as size + zlib). A FLASHP takes its movie from its URL tag, or from a `movie/flash` entry named by
  its REF, extracted to the temp folder. Aladdin's screensaver points at an `activedesktop` entry, so its movie
  never loaded: `flash.c` gives the mate its XML packages with a `movie/flash` copy of each such .swf.
- Install: the first run copies itself to `installpath\exename.exe` and starts the copy (CREATE_SUSPENDED); the
  copy checks GetModuleFileName against that path. `guard.c` starts the mate's own exe again and `system.c`
  reports the copy's path (`[Install] RunAs` in ScreenMates.ini). The writability test uses GetTempFileNameA
  (redirected), registry strings must come back NUL-terminated.
- Screensaver: the mate writes a stub `.scr` that finds the window `<exename>Class1` and sends it 0x46C (show) /
  0x46D (end), or starts `<mate> -scrsvr`. Windows never gets it (SystemParametersInfo refused, registry virtual);
  the mate's own Preview button is served by `guard.c` sending those messages, ended by the user's next input.
- Temporary files go to `<mate>\redirected\Temp\`; each process deletes the ones it made when it ends.
- Character layer (2006-11 AdTools/ThinkDesktop: American Dad, Chicken Little, My Felix): a full-screen
  `AxFlashWindow` (ATL superclass of AtlAxWin, created by class atom) holds a windowless transparent noScale movie;
  the movie reports the character's `dirtyrect` by FSCommand, the mate draws the movie into its own bitmap
  (IViewObject::Draw) and shows that rectangle in a `DSMTrailF` layered window with UpdateLayeredWindow, which it
  takes through GetProcAddress. `screen.c` scales those calls (position, size, pixels). Each wrapped class has its
  own window procedure (an ATL superclass calls the base class's procedure, which must not lead back to its own).
  Ruffle's getBounds is off for some clips (My Felix: the rectangle half a character to the right and below the
  screen), so `flash.c` replaces a character layer's dirtyrect with where the frame really has pixels.
- ThinkDesktop (2010-11, My Felix): manifests ask for administrator rights and uiAccess; `tools/extract.py`
  writes `asInvoker` (same length) into our copy. They start their installed copy with ShellExecuteEx (served like
  CreateProcess). Protocol: FSCommands `mainflashloaded`, `getsavedlocalsettings`..., answers in batches through
  SetVariable `scriptCommands` / `screenMateCommands`.
- Verified: American Dad, Chicken Little (character dances after DANCE), Your Cottonelle Puppy, Tower of Terror
  demo, Looney Tunes, X-Men 2, GM Desktop Driver, Catherine, Blue Cross Desktop Pet, My Felix (both copies: intro,
  paws on the screen). Josie (horoscopes), Flu Tracker (US ZIP code) and No Boundaries (a "channel") start, but
  their content came from the internet.
- Verified: Aladdin (2005), Harry Potter Time-Turner (2004, HOTLIST_CLASS statement, then menu sections in Flash:
  cards with SetVariable loginfailed, Desktop Fun, Video Challenge with drag and drop), Ice Age (2002, no Flash).

## 16-bit mates (otvdm)

- otvdm/winevdm v0.9.0 (GPL-2.0, github.com/otya128/winevdm, release zip in `third_party/otvdm/`): a CPU emulator
  (vm86.dll) plus Wine's Win16 modules as 32-bit DLLs in `dll\` (krnl386.exe16, user.exe16, gdi.exe16,
  mmsystem.dll16...). Needs vcruntime140.dll (32-bit) and the Universal CRT (part of Windows 10/11).
- One shared `otvdm\` folder with our winmm.dll: DSOUND, imported by krnl386.exe16, loads it from otvdm's folder.
  `otvdm.exe <mate folder>\<mate>.exe`, started in the mate's folder. In `main.c`, when the program is otvdm(w).exe
  the mate's folder is the 16-bit program's (first argument), and the hooks go into every module of otvdm's folder,
  also those loaded later (LoadLibrary hooks).
- What otvdm calls differently: wide file functions (CreateFileW, GetTempPathW...: `system.c` passes them through
  the ANSI hooks), 8.3 paths (`SCREEN~1`: made long before redirecting), GetDCEx for GetDC16, StretchBlt for
  BitBlt16, RedrawWindow for InvalidateRect16. Class names are `WIN16<instance><name>` (`WIN16119FCHsmate`).
- Screen Mate Poo (the sheep) draws with GetDC on its window at every tick; otvdm releases DCs late (a cache), so
  a mate's GetDC drawing is presented after the message, not at ReleaseDC.
- krnl386.exe16 reports a 16-bit program's fatal error ("integer divide by 0") with NtRaiseHardError, which Windows
  shows on the user's desktop even for a program on the hidden test desktop (it happened once in a survey).
  `guard.c` turns hard errors into a message box of the mate's own; deskrun starts programs with
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX).
- otvdm makes an empty `C` folder in its own folder (its drive-root redirection) before our DLL is loaded.
- In the low-integrity tests the user's Temp folder is not writable: without our redirection every CodeHammer mate
  died writing its MIDI music to a temp file (GP fault in the C runtime).
- Packages with their own files are unpacked whole (`tools/ne_pack.py`): the Evangelion ActWin mates
  (ACTWINHK.DLL), Pikachu (LHA.DLL, PIKADLL.DLL), Maria and Tsubaki (Japanese Visual Basic 2 runtime VBRJP200.DLL,
  only in maria.zip). Neko98 (in a PKSFX) is 32-bit; Eminem is a 16-bit screensaver (OX16 engine).
- "GLBS Install" (CHIP, chipboz61, ECON3, ISSSAVER, RSPCAFOX, TW) is the Wise installer (Great Lakes Business
  Solutions): its files are raw deflate streams, found by `tools/wise_extract.py` (inflates at every offset).
  ECON3, ISSSAVER and TW hold only screensavers (The Economist, ISS, Stargate); RSPCAFOX the fox already in the
  inventory; CHIP and chipboz61 two builds of Orangey Tangs (McVitie's Jaffa Cakes): TANG.exe plus the character
  modules CHIP.exe and BOZ.exe (NE libraries, flag 0x8000), which TANG finds as `TANGS\*.tng`: without them it
  crashes (#GP in its animation code). Layout `work/w16/tangs_a|tangs_61/TANG.exe, TANGS/CHIP.tng, TANGS/BOZ.tng`.
  A windowed virtual-pet game (640x480), shown at 2x. Running the installers themselves needed: SearchPath of a
  redirected file (otvdm's LoadLibrary16 of the helper DLL it unpacked to the Windows folder) and 8.3
  ProgramFiles/CommonProgramFiles in the environment (a 16-bit installer refuses "C:\Program Files (x86)").
  The destination dialog still refuses the default folder (it is a directory list, not an edit field); the
  extraction makes running them unnecessary.
- Maria and Tsubaki (VB2) fake transparency: they hide the form, copy the screen where it goes and draw the sprite
  over the copy with a mask. `key_panel` (screen.c): a top-level panel of the copy's size becomes colour keyed and
  the copy gives the key colour. Their form keeps its DC (CS_OWNDC), never released: a panel's bitmap keeps its DC
  when resized, and panels drawn through a held DC are presented after each message. Windows 3.x did not move a
  window that SetWindowPos hid (SWP_HIDEWINDOW): Maria "parks" its form far away so; emulated for 16-bit programs
  (not for SWP_SHOWWINDOW: the CodeHammer mates place themselves with it).
- Mole (CreateDC("DISPLAY")) and Kilroy (GetDC(NULL)) draw on the screen itself, over a saved copy of what was
  under them that they put back. Windows composes the desktop, so that drawing is lost: it goes to a canvas, a
  click-through colour-keyed topmost window over the whole screen (`overlay_*` in screen.c), made on the first such
  drawing. Copies from the screen: mates and keyed panels get the key colour; sprite-sized copies (under half the
  screen each way) of other programs come from the canvas (so putting the background back leaves no trace);
  bigger ones are the real desktop (Get Saddam plays on a picture of it). Kilroy's prank starts after a random
  delay (up to about a minute) and peeks over the active window's top edge.
- ActWin (Evangelion, Rei...) and Pikapika the rabbit draw their sprite with a plain BitBlt on a black background:
  the black rectangle is the original look (Windows 3.x had no transparent windows). The other Evangelion set
  (ANGEL, ASUKA, GENDO, HIKARI, KAORU, MAYA, MISATO, PENPEN, REI, RITUKO, SHINJI) and Mikan fake transparency like
  Maria: keyed panels.
- Fred and Xmas Fred: a window without a background brush that copies its own picture as the background (under
  Windows 3.x an unpainted window showed the screen behind it). `own_copy` (screen.c, 16-bit only): such a
  top-level panel becomes colour keyed and its picture the key colour, again after each move or resize.
- RSPCA (16-bit CodeHammer engine) has one window class per animal (foxy, badgery, cubby, cubhousey, rabbity,
  scrappy): added to MATE_CLASSES.
- otvdm makes its dialogs with DialogBoxIndirectParamA/CreateDialogIndirectParamA (templates in memory): hooked
  in otvdm only, a dialog without controls is a picture, drawn at the logical size and enlarged (kny16, Baumann,
  the AdTools Christmas card, Virtual Petting). MFC 32-bit programs make their windows through the same calls.
- The CodeHammerApp Christmas cards (IMagic, SolidWks, Telstra, deltek, rapsanta, kny16) and Orangey Tangs draw
  with GetDC outside WM_PAINT: PrintWindow captures of them are black, the `panel<N>_*.bmp` shots are right.
- Bart for Windows: an info dialog that closes itself after 20 s, then only a 200 ms timer that calls nothing.
- Test aids: `SMATE_KEEP_TEMP=1` keeps the temp files a program made (installers' unpacked files); deskrun's
  `settext <class> <text>` action sets a dialog's edit field; shots `keyed<N>_*.bmp` (keyed panels) and
  `canvas_*.bmp`.
- `tools/check_clean.py` lists C:\Windows\bootstat.dat and setupact.log apart: Windows writes them itself.

## Release (`tools/make_dist.py`)

- `work\dist\ScreenMates Revived\`: ScreenMates.exe (launcher, `launcher/launcher.c`) + mates.txt, one
  ScreenMates.ini, ruffle_flash.dll + vcruntime140.dll, `mates\<name>\` (exe + winmm.dll), `mates16\<name>\`,
  `otvdm\` (pristine v0.9.0 + winmm.dll + vcruntime140.dll). Only the mates' own files: test leftovers are left out.
- The DLL finds ruffle_flash.dll and ScreenMates.ini in the mate's folder or one or two folders up
  (`shared_path`); settings: the mate's own ini (written at run time, [Install] RunAs) first, then the shared one.
- The launcher starts 16-bit mates with otvdmw.exe: otvdm.exe is a console program.
- Left out: GLBS installers (CHIP, chipboz61, ECON3, ISSSAVER, RSPCAFOX, TW), kissfish (setup), TANG (without its
  modules), happyhse, pryszcze, copierp, hp (crash in otvdm).
