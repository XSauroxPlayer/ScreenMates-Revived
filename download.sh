#!/bin/sh
# Downloads the screenmate sources from archive.org as archives (never loose exes: the antivirus removes them).
cd "$(dirname "$0")/sources"
big="HumorousPrograms/HumorousWindowsApps.zip toonedcom-messagemates/MessageMates.zip screenmates-collection-by-bunbunny.com/Screenmates%20Collection%20by%20Bunbunny.com.rar"
for u in $big; do
  f=$(basename "$u" | sed 's/%20/ /g')
  curl -s -L -C - -A "Mozilla/5.0" -o "$f" "https://archive.org/download/$u"
  echo "$f $(stat -c %s "$f")"
done
small="The-Felix-Screenmates felix2_virtualfelix Twinings Kamcat rspca-fox StuartLittleMSG giant_202108 boris1p eminem_202610 meowpal american-dad-screen-mate american-dad-screen-mate_202304 the-simpsons-screenmates simpsons-the-movie-1440-900 cabbitin picachu_202502 runkitty 3dkitty greenkitty hunter_tuntown goldship mikan-seijin-screenmate orange00 kiwiPet hamsterball_screenmate Scmpoo spacegoofsbud cool-spot-setup familyguydeskbuddy desktop_buddy bomber32e panda_desktopbuddy badtzmw topcat_202307 doraemon_202307 pompompurindesktoptoy jeugdagent Draggable_Dan sparkle-the-desktop-pony crash_bandicoot_desktop_character chip-and-boz"
for id in $small; do
  [ -s "item_$id.zip" ] || curl -s -L -A "Mozilla/5.0" -o "item_$id.zip" "https://archive.org/compress/$id"
  echo "item_$id.zip $(stat -c %s "item_$id.zip")"
done
