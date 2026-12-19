# PLAYER PLUS

A free VCV Rack 2 module by **NoiZee ToyZ**, part of **[SynTHBloK](https://github.com/NoiZeeToyZ/SynTHBloK)**.

> **To use it, install SynTHBloK.** This repo shows the module's code, pictures and history. The module itself ships
> in SynTHBloK 2.4.1, the one free plugin with all 31 NoiZee ToyZ modules, so it never shows up twice in your rack.
> In VCV Rack: **Library**, search **SynTHBloK**, **Add**. Or download it from the [SynTHBloK releases](https://github.com/NoiZeeToyZ/SynTHBloK/releases).

<img src="images/Player.png" height="380" alt="Player Plus in VCV Rack"> <img src="images/PlayerView.png" height="380" alt="MIDI + Expansion in VCV Rack">

A MIDI file player with sixteen track outputs, each with pitch, gate and velocity. Load files by drag and drop, from the load button, or from a watched folder, and click any track row on the display to choose which output a file goes to. Run, reset and clock in, track and loop progress bars, and sync outs for the 16th clock, reset and end.

MIDI + Expansion: Snap it to the right of the Player Plus and it shows what the Player is playing. A scrolling piano roll draws every track in its own colour with a playhead, and click it to zoom between 2, 4, 8 and 16 bars. Track chips show which of the sixteen tracks are active: click one to mute it, Shift-click to solo it, right-click to hide it in the roll. The channel numbers pulse gently with each note, and a transport readout shows bar, tempo and time with a progress bar.

## In this repo

Modules: **Player Plus**, **MIDI + Expansion**. Code as in SynTHBloK 2.4.1:

- [`src/BoldFont.hpp`](src/BoldFont.hpp)
- [`src/JackRings.hpp`](src/JackRings.hpp)
- [`src/MidiFile.hpp`](src/MidiFile.hpp)
- [`src/NztGrayKnob.hpp`](src/NztGrayKnob.hpp)
- [`src/NztTitleFont.hpp`](src/NztTitleFont.hpp)
- [`src/PlayerLink.hpp`](src/PlayerLink.hpp)
- [`src/SynTHBloKPlayer.cpp`](src/SynTHBloKPlayer.cpp)
- [`src/SynTHBloKPlayerView.cpp`](src/SynTHBloKPlayerView.cpp)
- [`src/SynTHBloKPlayerView_layout.hpp`](src/SynTHBloKPlayerView_layout.hpp)
- [`src/plugin.hpp`](src/plugin.hpp)

To build it, build the whole plugin: [NoiZeeToyZ/SynTHBloK](https://github.com/NoiZeeToyZ/SynTHBloK) (`make`, `make dist`, `make install`).

## History

- [This repo's history](https://github.com/NoiZeeToyZ/SynTHBloK-PlayerPlus/commits): from when PLAYER PLUS was its own plugin, then these updates from SynTHBloK
- [Every change to `src/SynTHBloKPlayer.cpp` in SynTHBloK](https://github.com/NoiZeeToyZ/SynTHBloK/commits/master/src/SynTHBloKPlayer.cpp)
- [Every change to `src/SynTHBloKPlayerView.cpp` in SynTHBloK](https://github.com/NoiZeeToyZ/SynTHBloK/commits/master/src/SynTHBloKPlayerView.cpp)
- [All SynTHBloK releases](https://github.com/NoiZeeToyZ/SynTHBloK/releases)

## Licence

GPL-3.0-or-later (see `LICENSE.txt`). The SynTHBloK and NoiZee ToyZ names and logos are not covered by the licence.

[NoiZee ToyZ on GitHub](https://github.com/NoiZeeToyZ) · [noizeetoyz.liquidnick.com](https://noizeetoyz.liquidnick.com)
