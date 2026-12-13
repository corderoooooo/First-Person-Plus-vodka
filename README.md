# First Person Plus (VODKA)

Improves **VODKA's first person** (F7) through **ViceHook** (Xbox Series 1.0.2.1 build):

- **Fixed FOV** (120° by default): no zoom when aiming.
- **Bodycam-style motion**: step sway, a camera with weight that trails and slightly overshoots your turns, leaning into sideways movement, dipping when you brake or accelerate, breathing, hand shake, landing jolts and recoil when shooting. It calms down while aiming.
- **Lens vignette in first person**: the game's own dark aiming vignette, kept on while you are in first person. The game draws it itself, so it costs nothing and does not cause stutter.

It does not use a script camera: it edits the game's own camera frame at the same point VODKA uses for its first-person FOV, chaining in front of VODKA's hook. That means no added latency, the weapon wheel keeps working and the game's aim is unchanged (the motion is visual only).

## Requirements

- Xbox Series **1.0.2.1** build with **VODKA** (tested with 0.7.0).
- **ViceHook** in VODKA's `mods` folder.

## Installation

1. Download the latest version from [Releases](../../releases) or the `release` folder.
2. Copy into VODKA's `mods` folder (next to `ViceHook.dll`):
   - `FirstPersonPlus.asi`
   - `FirstPersonPlus.ini`
3. Start the game and turn on VODKA's first person with **F7**.

**J** turns the mod on and off. Do not reload ViceHook plugins while the game is running: this mod patches live game code. Close and reopen the game to apply changes.

## Settings (`FirstPersonPlus.ini`)

| Option | What it does |
|---|---|
| `fov` | First-person FOV (horizontal degrees at 16:9). `0` = keep VODKA's FOV and the game's zoom |
| `sway` | Step sway and breathing |
| `shake` | Hand shake |
| `lag` | Inertia and tilt when turning |
| `recoil` | Recoil when shooting |
| `vignette` | First-person lens vignette (`1` on, `0` off). Needs VODKA's **Aim & Speed Vignette** option on (F10 → Picture) |

Multipliers go from 0 (off) to 2 (double).

## Changelog

### 2.0
- Bodycam-style camera weight: the view trails your turns and catches up with a slight overshoot.
- Leans into sideways movement and dips when you brake or accelerate.
- Stronger, smoother motion (no more wobble or jerky shakes).
- First-person lens vignette drawn by the game itself (no overlay, no stutter).
- Removed the old overlay vignette.

### 1.0
- Fixed first-person FOV (no zoom when aiming) and bodycam-style motion on VODKA's first person.

## Building

With MinGW-w64:

```bash
x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi src/FirstPersonPlus.cpp
```

Or run `build.sh` / `build.bat`.

## Credits

- Camera offsets and checks: VODKA 0.7.0, `apps/larp/src/first_person_fov.rs` (skuza and contributors, GPL-3.0-or-later).
- Aiming vignette location: VODKA's `AimVignette` hook, from Darner (TrustNo1) and ZiZc3's VI-Patch (GPL-3.0).
- ViceHook for its plugin API and native database.

## License

GPL-3.0-or-later, like VODKA, which the offsets come from. See [LICENSE](LICENSE).
