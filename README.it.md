# ScreenMates Revived

*[English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

> [!WARNING]
> **Probabilmente il tuo antivirus segnalerà lo zip della release.** Contiene 747 programmi del 1996-2011 e molti
> erano "message mate" pubblicitari mandati per e-mail: Windows Defender e altri antivirus li segnalano **per
> euristica** (nomi come `Wacatac!ml`, `Occamy`, `Kepavll!rfn`, `Misleading:Lodi`), perché gli originali si
> scompattavano in memoria e si installavano da soli. Lo zip contiene i programmi **già scompattati, senza i loro
> installatori**, e la nostra `winmm.dll` blocca quello che gli originali facevano alle tue spalle: niente
> internet, niente e-mail, nessun altro programma avviato, niente scritto fuori dalla cartella (vedi
> [Cosa sistema](#cosa-sistema)).
>
> Restano comunque programmi vecchi di autori sconosciuti. **Scaricalo solo se lo accetti.** Se l'antivirus
> cancella dei file, i mate che contenevano smettono di funzionare; puoi tenere la cartella aggiungendola come
> esclusione nell'antivirus, a tuo rischio. Tutto ciò che aggiunge questo progetto (launcher, DLL, strumenti) è
> costruito dal codice sorgente di questo repository.

Centinaia di **screen mate**, message mate e scherzi per il desktop del 1996-2011 (CodeHammer, AdTools,
ThinkDesktop, mate per Windows 3.x e altri) su Windows 10 e 11: personaggi che camminano sul desktop, sulle barre
del titolo e sulla barra delle applicazioni. Nessuna installazione, più grandi sugli schermi ad alta risoluzione,
niente scritto in Windows.

![Il launcher e alcuni mate](docs/screenshot.png)

## Giocare

1. Leggi l'avvertenza qui sopra. Scarica `ScreenMates-Revived.zip` dalle [release](../../releases) ed estrailo
   dove vuoi.
2. Avvia `ScreenMates.exe`, scegli un mate (scrivi nella casella di ricerca per trovarlo) e premi **Start** o
   Invio.

Possono girare più mate insieme. Con il tasto destro su un mate si apre il suo menu (quasi tutti hanno Exit);
**Stop all** chiude tutti i mate avviati dal launcher. Molti mate AdTools mostrano prima una "Installation Notice"
(premi I agree: non viene installato nulla) e un piccolo pannello: lì premi Play.

## Cosa sistema

Ogni mate è il programma originale non modificato (i wrapper AdTools sono scompattati: il programma interno, con
le sue risorse), accanto alla nostra `winmm.dll`, che carica dalla propria cartella. La DLL:

- disegna i mate in finestre con trasparenza per pixel: gli originali copiavano lo schermo sotto di loro, cosa che
  da Windows Vista in poi mostra riquadri di schermo vecchio e scie;
- li ingrandisce sugli schermi grandi (il mate vede uno schermo più piccolo e le sue immagini vengono scalate), con
  pixel netti o sfumati, e rende il programma DPI aware, così Windows non lo sfoca; anche i pannelli e le finestre
  delle opzioni;
- reindirizza tutto ciò che un mate scriverebbe in Windows (registro, `Programmi`, `AppData`, menu Start, file
  temporanei, la sua "installazione") in `redirected\` e `registry.ini` nella sua cartella;
- blocca rete, e-mail, disconnessioni del modem, altri programmi e processi, impostazioni di sistema; a un mate che
  si copia in `Programmi` e avvia la copia viene fatto credere di essere già installato;
- fa girare i mate Flash (2004-2011) con [Ruffle](https://ruffle.rs) al posto di Flash Player, tramite un proprio
  sostituto dell'ActiveX Shockwave Flash;
- fa girare i mate per Windows 3.x in [otvdm/winevdm](https://github.com/otya128/winevdm), rendendo vera la loro
  finta trasparenza (copie dello schermo) e tenendo lontane le finestre di errore di Windows.

## Impostazioni

`ScreenMates.ini` accanto al launcher (pulsante **Settings**):

| Chiave | Valori |
| --- | --- |
| `[Display] Scale` | `auto` (predefinito: grande come su uno schermo 1024x768 dell'epoca; 1,5 a 1080p, 2 a 1440p, 3 a 2160p), o da `1` a `8` |
| `[Display] Filter` | `auto` (predefinito: pixel netti per i numeri interi, sfumati altrimenti), `nearest`, `smooth` |
| `[Flash] GPU` | `0` (predefinito: disegno software), `1` (scheda grafica; il driver tiene una cache degli shader nel tuo profilo) |
| `[Debug] LogLevel` | `0` nessun log, `1` avvio e problemi, `2` tutto (`screenmates_log.txt` nella cartella del mate) |

Un `ScreenMates.ini` nella cartella di un mate ha la precedenza.

## Cosa resta fuori

Gli installatori (i setup Wise GLBS, un setup di MOPy Fish) e quattro programmi per Windows 3.x che vanno in crash
dentro otvdm (happyhse, pryszcze, copierp, hp). Alcune app di contenuti (Josie, Flu Tracker, No Boundaries)
partono, ma i loro contenuti arrivavano da internet. Gli altri motori dell'epoca (shimeji, Desktop Ponies,
Neko...) non fanno parte di questa release.

## Compilare

Servono Visual Studio 2022 (C++), Python 3 con `pefile` e `Pillow`, 7-Zip, Rust (rustup; la toolchain è fissata in
`ruffle_flash/rust-toolchain.toml`, target `i686-pc-windows-msvc`) e un runtime Java per la build di Ruffle.

```
download.sh                                   :: gli archivi originali da archive.org -> sources\
python -I tools\inventory.py                  :: inventory.tsv (legge gli archivi in memoria)
python -I tools\extract.py --family           :: mate a 32 bit -> work\<nome>\
python -I tools\ne_dump.py                    :: mate a 16 bit (vedi NOTES.md, "16-bit mates")
python -I tools\ne_setup.py                   ::   -> work\w16\<nome>\  (pacchetti: tools\ne_pack.py, tools\wise_extract.py)
git clone https://github.com/ruffle-rs/ruffle third_party\ruffle
git -C third_party\ruffle checkout e5f3ecfc && git -C third_party\ruffle apply ..\ruffle.patch
ruffle_flash\build.bat                        :: ruffle_flash.dll
build.bat                                     :: winmm.dll, ScreenMates.exe, deskrun.exe
python -I tools\make_dist.py                  :: work\dist\ScreenMates Revived\ e ScreenMates-Revived.zip
```

otvdm v0.9.0 va in `third_party\otvdm\otvdm-v0.9.0` (dalle sue [release](https://github.com/otya128/winevdm/releases)).
`third_party/wgpu-hal-30.0.2` è wgpu-hal con una correzione per Direct3D 12 a 32 bit; `third_party/ruffle.patch`
aggiunge SetVariable/GetVariable al player di Ruffle. Tieni `work\` come unica cartella che l'antivirus lascia
stare: gli strumenti non scrivono mai un programma altrove.

## Test

`tools/run_test.ps1` fa girare un mate isolato: su un desktop nascosto tutto suo, con un token a bassa integrità in
un job object (`tools/deskrun.c`), così non compare nulla sullo schermo e non può scrivere fuori da `work\`;
`tools/check_clean.py` dimostra poi che Windows non è stato modificato. `tools/survey.py` prova così ogni mate.
`NOTES.md` contiene i formati, i motori e le insidie.

## Licenza

Il codice di questo repository è sotto licenza MIT (vedi `LICENSE`). Ruffle (MIT/Apache-2.0), wgpu-hal
(MIT/Apache-2.0) e otvdm (GPL-2.0) mantengono le loro licenze.
I mate e i loro dati appartengono ai rispettivi titolari dei diritti.

## Supporto

Questo progetto è gratuito. Se ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
