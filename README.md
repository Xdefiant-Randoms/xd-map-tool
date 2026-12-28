# xd-map-tool

A desktop editor for making custom **XDefiant** maps: bring in a map, set up the gameplay, check it, and build a package for a dedicated server.

**Made by [bodnjenie](https://github.com/bodnjenie14).** Using any of this? [Credit is required](#credit-and-licence).

## What's inside

- **Map import:** CoD4-style `.map` sources, `.cast` models, and captured Black Ops Cold War maps
- **3D viewport:** move, rotate and snap, with a game-quality preview using Filament
- **Gameplay setup:** team spawns, objectives, volumes, collision and lighting
- **Bot waypoints:** generate a route graph from collision, then fix it by hand
- **Zombies workspace:** spawners, zones, rounds and a script editor
- **zscript:** a small scripting language with its own compiler, bytecode checker and VM, plus a converter for part of GSC
- **Package builder:** checks the project, then writes one `.xdmap` file
- **Python tools:** game texture, mesh and archive readers in `tools/xd`, Cold War map capture in `tools/cw_capture`, and a script that turns player models into zombies in `tools/zombie_chars`

## How the projects fit together

| Repo | What it does |
| --- | --- |
| [xd-server](https://github.com/Xdefiant-Randoms/xd-server) | The master and dedicated servers |
| [xd-client](https://github.com/Xdefiant-Randoms/xd-client) | Launcher and client mod that connect the game to the server |
| **xd-map-tool** | Editor for custom maps and Zombies (this repo) |
| [xd-upc-emu](https://github.com/Xdefiant-Randoms/xd-upc-emu) | Ubisoft Connect emulator the game loads |
| [xdef_animations](https://github.com/Xdefiant-Randoms/xdef_animations) | Hand-built zombie animations |

## Building

You need Windows x64 and Visual Studio 2026 with the C++ workload (toolset `v145`).

```powershell
powershell -ExecutionPolicy Bypass -File tools\fetch_filament.ps1
.\generate.bat
```

The first command downloads Google Filament, which takes about 2.4 GB on disk. Then open `build/xd-map-tool.sln` and build `Release`. You get `xd_map_tool.exe` and the `zscript-cli` command-line compiler.

Clone [xd-server](https://github.com/Xdefiant-Randoms/xd-server) next to this folder, or set its path in the tool's settings, so the editor can find the server's map files.

This repo has no game files or maps. The Python tools need Python 3 with `numpy`; the character tools also need `scipy`, `opencv-python`, `Pillow` and Blender.

## A taste of zscript

```zs
fn main()
{
    level.message = "Zombies script started";
    log(level.message);
    wait(1);
    log("One second later");
}
```

## Credit and licence

You can use, change and share this, as long as you **credit bodnjenie and link back**. Put this somewhere people will see it, such as your README, credits screen or video description:

> Based on xd-map-tool by bodnjenie - https://github.com/Xdefiant-Randoms/xd-map-tool

Licensed under the [GNU GPL v3](LICENSE) or later. If you share your own version, its source code has to be public under the same licence, and [NOTICE](NOTICE) has to stay with it. The credit requirement is an extra term allowed by section 7(b) of the GPL.

Other people's libraries in `deps` keep their own licences.

This is a fan project. It is not made or endorsed by Ubisoft. XDefiant, its artwork and its logos belong to Ubisoft, and the fonts belong to their owners. The licence here doesn't cover them.

## Project status

**This project is no longer in development** :D

It's here for devs to take inspiration from. If it helps you, credit me back.
