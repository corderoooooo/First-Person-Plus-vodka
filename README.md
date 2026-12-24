<p align="center"><img src="assets/logo.svg" alt="VICam" width="600"></p>

# VICam

A bodycam-style first person (formerly *First Person Plus*). It improves **VODKA's first person** (F7) through **ViceHook** (Xbox Series 1.0.2.1 build):

- **Fixed FOV** (125° by default) at all times: no zoom when aiming, and the same FOV in vehicles.
- **Steady view in and out of vehicles**: getting in is one smooth turn to the front, and getting out keeps you looking the same way, instead of the camera spinning round.
- **The gun stays forward**: when you stop aiming, a rifle or shotgun keeps pointing ahead instead of swinging sideways across the picture.
- **No shoulder in the way**: the left shoulder stays below the picture while you aim.
- **In-game menu** (**U**) to change every setting while you play.
- **Bodycam-style motion**: step sway, a camera with weight that trails and slightly overshoots your turns, leaning into sideways movement, dipping when you brake or accelerate, breathing, hand shake, landing jolts and recoil when shooting. It calms down while aiming and is toned down in vehicles. How soft it feels is adjustable.
- **Lens vignette in first person**: the game's own dark aiming vignette, kept on while you are in first person. The game draws it itself, so it costs nothing and does not cause stutter.

It does not use a script camera: it edits the game's own camera frame at the same point VODKA uses for its first-person FOV, chaining in front of VODKA's hook. That means no added latency, the weapon wheel keeps working and the game's aim is unchanged (the motion is visual only).

## Known issues

- **The dot of reflex and holo sights is too big.** With a wide FOV the game draws it very large, and the **Sight dot size** setting (`sight_dot_size`) does not change it yet.
- **The neck is missing.** When you look down you can see into the collar of your clothes, with no neck inside. It may also show while aiming.

**New here?** Go to [Installation](#installation), then follow the [Tutorial](#tutorial).

## Requirements

- Xbox Series **1.0.2.1** build with **VODKA** (tested with 0.7.0 and 0.8.1).
- **ViceHook** in VODKA's `mods` folder.

## Installation

1. Download the latest version from [Releases](../../releases) or the `release` folder.
2. Copy into VODKA's `mods` folder (next to `ViceHook.dll`):
   - `FirstPersonPlus.asi`
   - `FirstPersonPlus.ini`

   The files keep their original names, so a new version replaces the old one.
3. Start the game and turn on VODKA's first person with **F7**.

Do not reload ViceHook plugins while the game is running: this mod patches live game code. Close and reopen the game to update the mod.

## Tutorial

### 1. Go into first person

Load your game and press **F7** (VODKA's first person). VICam is already on: you should see a wider view, and the camera should move with your steps.

### 2. Open the menu

Press **U**.

<img src="assets/menu.png" alt="Preview of the VICam menu" width="300">

| Keyboard | Controller | What it does |
|---|---|---|
| Up / Down | D-pad up / down | Choose a setting |
| Left / Right (hold to go faster) | D-pad left / right | Change it |
| Enter | A / Cross | Switch on or off |
| Backspace or U | B / Circle | Close the menu |

The menu opens with the keyboard; the controller works once it is open. You can still walk, look around and shoot, so you see each change as you make it. Changes save by themselves.

### 3. Set how wide you see

Move to **Field of view** and press Left or Right. The default is 125°. Lower it if the edges look too stretched, raise it to see more. Going below 60 gives you back the game's own view.

### 4. Set how much the camera moves

Walk, run and turn while you change these:

- **Step sway**: head movement from steps and breathing.
- **Hand shake**: the small movement of a hand-held camera.
- **Turn weight**: how much the camera trails your turns.
- **Recoil**: the kick when you shoot.
- **Smoothing**: higher is softer and less jittery.

Not sure where to start? Try one of these and adjust from there:

| Style | Step sway | Hand shake | Turn weight | Recoil | Smoothing |
|---|---|---|---|---|---|
| Calm (if you get motion sick) | 30% | 20% | 50% | 60% | 2.0 |
| Normal (the defaults) | 100% | 100% | 100% | 100% | 1.5 |
| Strong bodycam | 200% | 200% | 100% | 200% | 1.5 |

### 5. Turn it off, or start again

- **Mod** (first line) turns everything off or on. It is remembered the next time you play.
- **Reset to defaults** (last line): press Enter twice.

### If something doesn't work

| Problem | What to do |
|---|---|
| U does nothing | Check that `FirstPersonPlus.asi` is in the same `mods` folder as `ViceHook.dll`, then restart the game. If another mod uses U, change `menu_key` in the ini, for example to `F8` or `Ctrl+K` |
| The menu opens but nothing changes | Press **F7** to go into first person, and check that **Mod** is on |
| The vignette doesn't show | Turn on VODKA's **Aim & Speed Vignette** (F10 → Picture) |
| The arrow keys also move another mod's menu | Close the other menu first |
| **Sight dot size** does nothing | That is a [known issue](#known-issues) |
| Anything else | Open an [issue](../../issues) and attach `FirstPersonPlus.log` from the `mods` folder |

## Settings (`FirstPersonPlus.ini`)

The menu changes all of these except `menu_key`. You can also edit the file by hand.

| Option | What it does |
|---|---|
| `enabled` | `1` = mod on, `0` = off. The menu changes it and the mod remembers it |
| `menu_key` | Opens the menu (default `U`, `none` = no menu) |
| `fov` | First-person FOV (horizontal degrees at 16:9). `0` = keep VODKA's FOV and the game's zoom |
| `vehicle_fov` | `1` = the same fixed FOV in vehicles, `0` = leave vehicles alone |
| `steady_exit` | `1` = steady view while getting in and out of vehicles, `0` = the game's own behaviour |
| `keep_gun_forward` | `1` = a rifle or shotgun is lowered straight down when you stop aiming, `0` = the game's own move |
| `hide_shoulder` | `1` = the left shoulder stays below the picture while aiming, `0` = the game's own pose |
| `sight_dot_size` | Meant to resize the reflex / holo dot. It has no effect yet, see [Known issues](#known-issues) |
| `sway` | Step sway and breathing |
| `shake` | Hand shake |
| `lag` | Inertia and tilt when turning |
| `recoil` | Recoil when shooting |
| `smoothing` | How soft the motion is: `1` = light, higher = softer and less jittery (1 to 3, default 1.5) |
| `vignette` | First-person lens vignette (`1` on, `0` off). Needs VODKA's **Aim & Speed Vignette** option on (F10 → Picture) |

`sway`, `shake`, `lag` and `recoil` are multipliers: 0 = off, 1 = normal, 2 = double. The menu shows them as percentages, up to 300%.

Changes to these settings are picked up about a second after you save the file, while the game runs.

The mod writes what it sees to `FirstPersonPlus.log` next to it.

## Changelog

### 2.4.1
- Fixes while aiming.
- Listed the problems with the sight dot and the neck under [Known issues](#known-issues).

### 2.4
- No shoulder in the picture while aiming (`hide_shoulder`, "Hide shoulder" in the menu).
- Fixed the view zooming in with some reflex and holo sights: they keep your FOV again.

### 2.3
- A rifle or shotgun no longer swings sideways across the picture when you stop aiming (`keep_gun_forward`).

### 2.2
- Fixed stutter and visual artifacts while getting in and out of vehicles.

### 2.1
- The project is now called **VICam**.
- In-game menu to change every setting live (`U`). The **J** key no longer turns the mod on and off.
- The view no longer spins round when you get in or out of a vehicle (`steady_exit`).
- Default FOV raised from 120° to 125°.
- The motion no longer resets when the game moves the camera to another map sector.

### 2.0
- The FOV now stays exactly the same at all times: walking, aiming and in vehicles (`vehicle_fov`).
- Added `sight_dot_size` for the reflex and holo dot (it turned out not to work, see [Known issues](#known-issues)).
- Bodycam-style camera weight: the view trails your turns and catches up with a slight overshoot.
- Leans into sideways movement and dips when you brake or accelerate.
- Stronger, smoother motion, with a `smoothing` setting (default 1.5) for how soft it feels. It also works in vehicles, at a reduced strength.
- Motion is stepped by the game's own frame-rate cap (20/30/40/60), so the sway does not judder against the game's movement.
- First-person lens vignette drawn by the game itself (no overlay, no stutter). Removed the old overlay vignette.
- Settings are read again when you save the file, without restarting the game.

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
