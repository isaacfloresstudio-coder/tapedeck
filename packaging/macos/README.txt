TapeDeck @VERSION@ for macOS
============================

TapeDeck is a simple multitrack recorder. This build runs on macOS 11 Big Sur
or later, on both Apple Silicon (M1 and later) and Intel Macs.


INSTALL
-------
1. Double-click the zip to unzip it (if your browser hasn't already).
2. Drag TapeDeck.app into your Applications folder.
3. Double-click TapeDeck once. macOS will say it can't check TapeDeck for
   malicious software, because the app isn't signed with an Apple Developer ID
   or notarized. Click Done (don't move it to the Bin).
4. Open System Settings > Privacy & Security, scroll down to Security, and
   click "Open Anyway" next to the line about TapeDeck. Confirm with your
   password or Touch ID, then click Open.
   (On macOS 14 and earlier you can also right-click TapeDeck > Open.)
   You only need to do this once per version.
5. When TapeDeck asks to use the microphone, click Allow. This covers audio
   interfaces too: without it, macOS gives TapeDeck silence and your takes
   come out empty. If you clicked Don't Allow, turn TapeDeck on again in
   System Settings > Privacy & Security > Microphone, then restart TapeDeck.
6. Allow access to your Documents folder when asked (that's where your
   library lives). If you use Wi-Fi sync with your phone, also allow
   TapeDeck to find devices on your local network.

Pick your interface in TapeDeck's Settings > AUDIO.


WHERE YOUR FILES LIVE
---------------------
- Your songs and recordings: Documents/TapeDeck Library. The library screen
  shows it under SAVED IN; OPEN FOLDER shows it in Finder, CHANGE... moves it.
- Books you SEND: Documents/TapeDeck Exports.
- Settings, autosave and sync pairing: ~/Library/Application Support/TapeDeck.
- Double-clicking a .tdbook (a book sent from your phone) imports it.


UPDATES
-------
Turn on update checks in TapeDeck's Settings > UPDATES (off by default) to be
told about new versions. To update, quit TapeDeck, download the new zip and
replace TapeDeck.app in Applications. Your songs are kept separately and are
not touched. A new version needs "Open Anyway" once more (step 4).


PRIVACY
-------
No accounts and no tracking. The only internet use is the optional update
check, which asks GitHub for the latest version number. Wi-Fi sync talks only
to your own phone on your own network.


LICENCE AND SOURCE
------------------
TapeDeck is free and open source under the GNU Affero General Public License
v3 (LICENSE.txt), copyright (c) 2026 Isaac Flores. The libraries and font it
includes are listed in THIRD_PARTY_NOTICES.txt.
Source code for this version:
https://github.com/isaacfloresstudio-coder/tapedeck/tree/@TAG@
