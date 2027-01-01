# Settings and configuration reference

<a id="top"></a>

[Back to the README](../README.md) | [Features](FEATURES.md)

- [Settings](#settings) (all the `tod.ini` keys)
- [Remastered effects](#remastered-effects)
- [Language](#language)
- [Frame rate and shader stutter](#frame-rate-and-shader-stutter)
- [Installer, updates and moving the game folder](#installer-updates-and-moving-the-game-folder)
- [What is installed where](#what-is-installed-where)

## Settings

Edit `tod.ini` (every line is explained inside), or press **F1** in the game (on a controller: hold
**SELECT** for two seconds) to open the settings page (tabs): **Video** (internal resolution, window mode and size, VSync, FPS
limit, aspect ratio, anti-aliasing, anisotropic filtering, texture sharpness, shadow and bloom resolution, FPS
counter, upscaling, field of view), **Remastered**, **System** (the
**game language**, button prompts, saves folder, update check, DualSense and Xbox trigger options, the
teleport window), **Cheats**, **Loadout**, **Boss fights**, **Controls** (keyboard and mouse bindings, mouse camera),
and **Credits**. "Apply and save"
writes `tod.ini`; everything applies at once, except the language (at the next start).

Defaults of this release: 1080p internal resolution (`RSX_SCALE = 1.5`), MSAA x4, anisotropic x16,
borderless window, VSync on, 60 fps target, English.

| Key | Meaning |
|---|---|
| `RSX_SCALE` | Internal resolution as a multiple of 1280x720: 1 = 720p, 1.5 = 1080p, 2 = 1440p, 3 = 4K (range 0.5 to 8). This is the biggest performance lever. |
| `RSX_AA` | `off`, `fxaa`, `msaa2`, `msaa4`, `msaa8`. At 4K we recommend MSAA x4, above all with the remastered effects on or with 8 GB of video memory; x8 is heavy and not recommended below an RTX 3080. |
| `RSX_ANISO` | Anisotropic filtering, 1 to 16 (default 16). |
| `RSX_DISPLAY`, `RSX_WINDOW` | `windowed` (with a size such as `1920x1080`; `RSX_WINDOW` is used only in this mode), `borderless` (a window over the whole screen) or `fullscreen` (exclusive full screen). Without a setting the game starts windowed; this release's `tod.ini` sets `borderless`. |
| `RSX_VSYNC` | 1 = sync to the monitor (default), 0 = off. |
| `TOD_FPS` | A cap (10 to 1000: 30, 60, 120...) or `lock60`. Above 60 VSync is switched off by itself (unless `RSX_VSYNC` is set) and the physics uses a smaller time step. 60 is what the port is tuned for. |
| `TOD_FPS_COUNTER` | 0 = off, 1 = FPS, 2 = detailed (FPS, frame time, 1% low of the last 5 s, GPU and CPU load, video memory). |
| `RSX_SHADOW_SCALE` | Resolution multiplier of the per-object shadow maps, on top of the internal resolution: 1, 2 (default, "High") or 4. F1 > Video; applies at once. |
| `RSX_BLOOM_SCALE` | The same for the bloom blur chain: 1, 2 (default) or 4. Applies at once. |
| `RSX_TEX_LOD_BIAS` | Texture sharpness: 0 (default), -0.5 or -1. Negative values pick sharper detail levels (more shimmer on fine patterns). Applies at once. |
| `TOD_ASPECT` | Ultrawide (a wider view, since 1.2.1), off by default (16:9); also F1 > Video > Aspect ratio: `21:9`, `32:9`, `43:18`, `<w>:<h>`, a ratio (1.2 to 4) or `auto`. See [Features](FEATURES.md#experimental-options-off-by-default). Applies at once. |
| `TOD_PROMPTS` | Button icons: `auto` (follows the last used device), `ps3`, `ps4`, `ps5`, `xbox`, `switch`, `keyboard`. |
| `TOD_ARMOR_LOOK` | 1.2.1: `hidden` = Ratchet keeps his normal suit whatever armor is equipped (the armor still protects him; saves are unchanged). F1 > System and Options; applies at once. |
| `TOD_REMOVE_HELMET` | 1.2.1: `1` = Ratchet takes the armor's helmet off and shows his face (the armor stays and still protects him). F1 > System and Options; applies at once. |
| `TOD_DIFFICULTY` | 1.3.0: `story`, `easy`, `medium` (default), `hard` or `extreme`. Options > GAME OPTIONS > DIFFICULTY; applies at once. Used while `TOD_DIFF_LOCK` is on. |
| `TOD_DIFF_LOCK` | 1.3.0: `1` (default) = the game's dynamic difficulty is held at the `TOD_DIFFICULTY` level; `0` = the game's own dynamic difficulty (it climbs to the hardest level too fast in this port; not fixed). Applies at once. |
| `TOD_DECRYPT_FPS` | 1.3.0 ([#30](https://github.com/Re-TeRo17/ratchet-tod-recomp/issues/30)): `1` (default) = the frame rate is held at 60 while the decrypter minigame runs, when `TOD_FPS` is above 60; `0` = off. |
| `TOD_GAME_FONT` | 1.3.0: the game's own font in the port's menus (on by default; `0` = off). |
| `TOD_SAVE_PICKER_OLD` | 1.3.0: `1` = the old save list instead of the new one with thumbnails and a "New save" row. |
| `TOD_COMBAT_LOG` | 1.3.0, off by default: `2` = on-screen damage, kills and XP per weapon (`1` also writes the lines to the log). Options > GAME OPTIONS. |
| `TOD_SHOP_ALL_WEAPONS` | 1.3.0, off by default: `1` = all weapons in every shop, `2` = the RYNO too. |
| `TOD_BAREFOOT` | 1.3.0, off by default: `1` = Ratchet goes barefoot. Applies at once. |
| `TOD_PAD_SWAP_R1R2`, `TOD_PAD_SWAP_L1L2` | 1.3.0, off by default ([#26](https://github.com/Re-TeRo17/ratchet-tod-recomp/issues/26)): `1` = R1 and R2 (or L1 and L2) trade places on every controller. F1 > System. |
| `TOD_UI_FULLRECT` | 1.3.0: ultrawide cutscene bars and fades at full width (on by default; `0` = off). |
| `TOD_MENU_SYNC` | 1.3.0: the fix for the vendor and weapon menu flicker (on by default; `0` = off). |
| `RSX_UPSCALE` | 2.0.0, off by default. Values: 1.3, 1.5, 2. Upscaling: the 3D scene is drawn smaller by this factor, then enlarged. Applies at once. |
| `RSX_FSR` | 2.0.0, default 1. Upscaling method: 0 = bilinear, 1 = FSR 1, 2 = FSR 2 (more detail, may leave faint trails behind moving characters). Only used with `RSX_UPSCALE`. Applies at once. |
| `TOD_FOV` | 2.0.0, off by default. Values: 5, 10, 15, 20. Wider field of view while playing, in degrees; cutscenes do not change. Applies at once. |
| `TOD_FREECAM` | 2.0.0, off by default. Values: 1. Free camera and photo mode on F6: Space stops the world, the wheel zooms, Z and X tilt, R resets, F9 saves a PNG in `screenshots`. Applies at once; the F11 effect viewer needs a restart. |
| `TOD_MOUSE` | `1` = the mouse turns the camera, off by default. Also F1 > Controls. |
| `TOD_MOUSE_DIRECT` | 2.0.0, off by default. Values: 1. The camera turns exactly as far as the mouse moves. Needs `TOD_MOUSE = 1`. |
| `TOD_MOUSE_SENS`, `TOD_MOUSE_INVERT_Y` | Mouse sensitivity (1 = default, 2 = twice as fast) and inverted vertical axis (`1`). Both need `TOD_MOUSE = 1`. |
| `TOD_DISCORD` | Discord Rich Presence, on by default; `0` = off. Applies at once. |
| `PPU_AUDIO_BOOST` | Higher priority for the audio threads, on by default; `0` = off. Applies at once. |
| `PAD_MOTION` | 2.0.0, off by default. Values: 1. Motion sensors of the controller. Applies at once. |
| `TOD_DPAD_WEAPONS` | 2.0.0, off by default. Values: 1. D-pad left and right change weapon. |
| `TOD_WAVES` | 2.0.0, off by default. Waves of the level's own enemies appear around Ratchet: 1 = small, 2 = medium, 3 = large. Applies at once. |
| `TOD_ZURKON_WEAPON` | 2.0.0, off by default. Values: 1. Mr. Zurkon becomes a weapon, sold in the shop, with ammo and upgrades. |
| `TOD_NANO_NOWAIT` | 2.0.0, off by default. Values: 1. Nanoswarmer without the long wait between swarms. |
| `TOD_BUZZ_BOOST` | 2.0.0, off by default. Values: 1. Stronger Buzz Blades: 1.5x damage, 300 ammo. |
| `TOD_SUBTITLE_BOX` | 2.0.0: `0` = subtitles without the dark box. |
| `PS3_LANG` | Game language, see below. |
| `AUDIO_LATENCY_MS`, `AUDIO_LOWLAT` | Audio safety margin (default 32 ms) and the experimental low-latency output (default off, the stable choice). |
| `TOD_SAVE_PICKER` | 1.1: the save slot list when saving and loading (on by default; 0 = off). |
| `TOD_LEVEL_STREAMS` | 1.1: the dialogue and ambient sound some levels stream from separate files (on by default; 0 = off). |
| `RSX_VCKEY_NODEF`, `RSX_TEXMASK_MEMO`, `RSX_FPSCAN_MEMO`, `TOD_COLL_HAND` | 1.1 speed-ups, all on by default. If something looks wrong on your PC, set one to 0 at a time and tell me which one helped. |
| `TOD_PERF_DEFAULTS` | 1.2.0 speed-ups (multi-threaded renderer, native collision, video-memory savings, frame pacing), all on by default. `TOD_PERF_DEFAULTS=0` as an environment variable goes back to 1.1; each one also has its own key (`RSX_LANES`, `RSX_RT_HEAP`, `RSX_VRAM_GOV`, `RSX_PACE_VBLANK`...). The native collision engine (`SPU_COLL_RING`) starts before `tod.ini` is read, so it can be turned off only as an environment variable. |
| `RSX_ZSNAP_KEEP`, `RSX_ZSNAP_ALT`, `RSX_GOV_MINKB`, `RSX_LANES_ZDEM_ASK`, `RSX_LANES_ZPRESS_PCT`, `RSX_SURFVIEW_LAZYZOWN`, `RSX_SURFVIEW_LAZYCOLOR` | 1.3.0 speed-ups for big fights, on by default (part of `TOD_PERF_DEFAULTS`). Defaults: `1`, `1`, `4096`, `1`, `97`, `1`, `1`. To turn one off: `0` (for `RSX_LANES_ZPRESS_PCT`, `80` is the 1.2 value). If something looks wrong on your PC, turn them off one at a time and tell me which one helped. |
| `TOD_PCORES` | 1.2.0: on Intel CPUs with P-cores and E-cores the game runs on the P-cores only (on by default; 0 = off). |
| `TOD_SHADER_PREWARM` | 1.2.0: 0 skips building the shipped pipelines before the game starts. |
| `RSX_CROP_BARS` | 1.2.0: 8 cuts the thin black bars at the top and bottom (as on the PS3) and stretches the picture 2.3% taller (off by default). |
| `TOD_UPDATE_CHECK`, `TOD_VERSION_TAG` | 1.1: check for a newer version at start, and the version shown on the title screen (both on; 0 = off). |
| `PS3_SAVEDATA_ROOT` | The folder that holds your saves. Default: `gamedata\dev_hdd0\home\00000001\savedata` next to `tod.exe`. Move or copy save folders only while the game is closed. |
| `TOD_LOG_V2` | 1 (default) writes the detailed log `log\tod_v2_<date>.jsonl`; 0 turns it off. Press F7 in game to put a mark in it. |
| `TOD_MINIDUMP` | 1 = a crash also writes a minidump next to `log\tod_crash.txt`. Default 0. |
| `TOD_TELEPORT` | Off by default: 1 = F5 opens a window to teleport between levels and to play the cutscenes and movies (also in F1 > System). |
| `PS3_VFS_ROOT` | Where the installed game is, if you moved the `game\disc` folder to another drive (for example `D:\Games\ToD\disc`). Empty = `game\disc` next to `tod.exe`. |

## Remastered effects

New in 2.0.0. All of them are off by default and need Direct3D 12. Turn them on in the game's options menu
(REMASTERED EFFECTS) or in F1; they apply at once. `1` = on, higher values = stronger. They cost graphics
card time, so turn on a few at a time.

| Key | Values | What it does |
|---|---|---|
| `RSX_WATER_FX` | 1, 2 | Better water and lava: waves, refraction, reflections, foam. |
| `RSX_FLOOR_REFL` | 1, 2 | Reflections on shiny floors. |
| `RSX_ICE_FX` | 1, 2 | Better ice and glass. |
| `RSX_METAL_FX` | 1, 2 | Metal reflects the scene: Clank, the wrench, armor parts, some level metal. |
| `RSX_MATERIAL_FX` | 1, 2 | More relief on stone, wood, cloth and leather. |
| `RSX_VEG_FX` | 1, 2 | Better foliage: light through the leaves, movement. |
| `RSX_FUR` | 1, 2 | Better fur for Ratchet. |
| `RSX_EYE_FX` | 1, 2 | Better eyes. |
| `RSX_SKY_FX` | 1, 2 | Better sky, with moving clouds. |
| `RSX_WEATHER_FX` | 1, 2 | Better snow and rain. |
| `RSX_FX_PLUS` | 1, 2 | Better smoke, fire, explosions and shots. |
| `RSX_SPARKS_FX` | 1, 2 | Better sparks and particles. |
| `RSX_LIGHTS` | 1, 2 | Fire and lasers light what is around them. |
| `RSX_HEAT` | 1, 2 | Heat haze. |
| `RSX_GI` | 1, 2 | Bounced light. |
| `RSX_CONTACT_SHADOWS` | 1, 2 | Small shadows where things touch. |
| `RSX_LIGHT_SHAFTS` | 1, 2 | Light shafts. |
| `RSX_DOF` | 1, 2 | Depth of field. |
| `RSX_MOTION_BLUR` | 1, 2 | Blur when the camera turns. |
| `RSX_AUTO_EXPOSURE` | 1 | Brightness adapts to the scene. |
| `RSX_VIGNETTE` | 1 | Slightly darker corners. |
| `RSX_CHROMATIC` | 1, 2 | Chromatic aberration. |
| `RSX_LENS_FLARE` | 1, 2 | Lens flares. |
| `RSX_SHARPEN` | 1, 2 | Sharpening. |
| `RSX_GRAIN` | 1, 2, 3 | Film grain, movies included. |
| `RSX_MOVIE_FSR` | 1 | Sharper full-screen movies (FSR 1, Direct3D 12). |

`RT_AO`, `RT_AO_QUALITY` and `RSX_SSR` (the old experimental options) are gone. Old lines in `tod.ini` do no harm.

## Language

The language is what the console would report: it selects the **text, the voices and the
subtitles** the disc offers for it. The installer asks for it; you can change it in F1 > System
(applies at the next start) or by editing `PS3_LANG` in `tod.ini`. Values: `english`, `english_gb`,
`french`, `german`, `spanish`, `italian`, `dutch`, `portuguese`, `swedish`, `norwegian`, `danish`,
`finnish`, `korean`, `chinese_t`, `japanese`. (Not every language has its own spoken dub; the game
falls back to what the disc contains.)

## Frame rate and shader stutter

- The game was made for 30 fps in many places. `TOD_FPS = 60` runs the game at 60 fps; above 60 the
  physics step is reduced and some effects may misbehave. Please report problems you see at 60 first.
- **Shaders are compiled before you play.** Since 1.2.0 the download includes `shaders\pipemap.bin`, a
  list of 1724 graphics pipelines (numbers only, nothing of the game). On the first start, or after a
  driver update, the game builds them once with a progress window (about 25 s), so new areas no longer
  stutter the first time an effect appears. The result is kept in `cache\`. (A cache itself is not
  shipped, because it would contain the game's own shaders.) Do not delete `cache\` unless
  asked to.

<sub><a href="#top">back to top</a></sub>

## Installer, updates and moving the game folder

The installer can be run again at any time (it replaces only the game files it installed). With the
game already installed, it can also just change the language.

The game tells you on the title screen and in F1 > System > Updates when a newer version is out
(`TOD_UPDATE_CHECK = 0` turns the check off; nothing is downloaded by itself). To keep the installed
game (`game\disc`) on another drive: close the game, move the `game\disc` folder there and write its
new path in `tod.ini`, for example `PS3_VFS_ROOT = D:\Games\ToD\disc`.

Command-line equivalent of the installer: `tod.exe --install --base <folder> <iso or disc folder>`
(and `tod.exe --check <file>` to see what the installer makes of a file).

<sub><a href="#top">back to top</a></sub>

## What is installed where

```
tod.exe, SDL2.dll, z.dll   the port (released with this download)
tod_v2.exe                 the same port for processors without AVX2: tod.exe starts it by itself
shaders\pipemap.bin        the map of graphics pipelines built before you play (from the download)
tod.default.ini            the default settings (from the download)
tod.ini                    your settings, made from tod.default.ini at the first start (also written by F1)
game\disc\                 a copy of your disc (PS3_GAME, PS3_DISC.SFB)   <- from your disc
elf\EBOOT.ELF              the decrypted game executable                  <- from your disc
cache\                     shader cache: built on the first start and added to while you play
gamedata\                  your saves
mods\                      optional, yours: files the game reads instead of its own (see FEATURES.md)
log\tod.log                the log of the last run, tod.previous.log the one before;
                           tod_v2_<date>.jsonl the detailed log, tod_crash.txt the crash report (if any)
```

The game executable is decrypted on your PC from your own disc. This download contains no part of
the game: no executable, no data, no shaders, no saves.

<sub><a href="#top">back to top</a></sub>
