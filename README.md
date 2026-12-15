# 0.13.0 and 0.14.0 side by side

| Scene | 0.13.0 | 0.14.0 | Speedup |
| --- | ---: | ---: | ---: |
| Load a save | 19.80 s | 2.05 s | 9.7x |
| Walk 150 steps | 2.53 s | 1.58 s | 1.6x |
| Wait 6 hours | 5.73 s | 1.92 s | 3.0x |

Median of 5 alternating runs per version. `timings.csv` has every run. Each animation plays the run closest to the median at real speed.

- Builds: official Linux x64 tiles builds, `e7b497637d4` (0.13.0) and `5bee3200b3d` (0.14.0).
- Computer: Ryzen 5 5600G, Radeon RX 9070, hardware compute, 1280x720 window at 60 Hz.
- World: one save made in 0.13.0 with the default mods. Every run starts from a fresh copy. The road was built with the Lua console and nearby animals were removed.
- Options: the defaults of each version, with vsync, sound, autosave and safe mode off in both.
- Load: from choosing the character in the main menu until the map shows.
- Walk: the key repeats faster than the game can step, until a wall after 150 steps.
- Wait: "6 hours" in the wait menu, until "You finish waiting."
