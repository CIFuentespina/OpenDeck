# OpenDeck 0.1 (Phases 1-2)
## Build (Windows)
Install Visual Studio 2022 (Desktop development with C++), CMake 3.22+ and Git, then:

    cmake -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release

The exe is in build/OpenDeck_artefacts/Release/. There is no installer yet.

## Controller setup
Pick an action in the drop-down, click MIDI Learn, move the control. Mappings are saved.
The top bar shows the raw bytes of the last MIDI message.
Keys: Q/W = play/cue deck 1, O/P = deck 2.

## Troubleshooting
- "No MIDI controller": check the BCD3000 in Device Manager. It needs Behringer's own driver,
  and 64-bit support on current Windows is doubtful. Close other DJ software.
- No sound: choose the output in Audio settings.
- JUCE has its own licence terms (AGPL or commercial); check them before distributing.
