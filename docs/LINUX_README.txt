Elite Beat Ouendan: Music LIVES -- Linux build

Elite Beat Agents, Osu! Tatakae! Ouendan and Ouendan 2, recompiled from the
Nintendo DS to run natively. Report anything odd on the Discord:
https://discord.gg/XGPhewDEtn

RUN
  1. Unpack anywhere and run ./eba-recomp (the launcher).
  2. Point each game at your own cartridge dump (EBA USA, Ouendan 1 and 2 Japan).
     Nothing of the games is included.
  3. Play. The mouse is the stylus; F1 opens the options bar (Input > Button mode
     for a controller or the keyboard).

NEEDS
  - 64-bit x86 Linux with glibc 2.35 or newer (Ubuntu 22.04+, Fedora 36+, Arch,
    Mint 21+, SteamOS 3). Check yours with: ldd --version
  - A graphics driver with OpenGL 4.5 (Mesa on AMD/Intel, or NVIDIA's driver).
  - X11 or Wayland, and PipeWire, PulseAudio or ALSA for sound.
  SDL3 is included in lib/.

OPTIONS
  Game > Unlock All (then restart the game): every song and difficulty, on a
  save of its own; achievements stay off while it is on.
  Look > Import osu! skin: an osu!standard skin's .osk, or skin.ini in its
  unpacked folder. (The file picker needs your desktop's portal or zenity.)

WHERE THINGS GO
  Saves, settings, customs and logs: ~/.local/share/eba-recomp/<game>/
  Put an empty file named portable.txt beside eba-recomp to keep them in
  userdata/ beside the program instead. Imported skins go in skins/ beside it.

NOT ON LINUX YET
  - Leaderboards and RetroAchievements sign-in (their network code is still
    Windows-only; the games play fine without them).
  - Customs Studio (the chart editor). Customs made elsewhere still play: put
    them in the customs folder of the game's save folder.

When you report a problem, include the game's log: the launcher's "Open log"
button, or ~/.local/share/eba-recomp/<game>/<game>.log
