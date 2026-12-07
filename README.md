
# The Ur-Quan Masters MegaMod — Orbital Edition

> This is a fork of [UQM-MegaMod](https://github.com/JHGuitarFreak/UQM-MegaMod) featuring an all-new, LLM-built **Precursor Orbital Mechanics** navigation mode that replaces the standard arcade in-system flight. Instead of gliding linearly across a flat map, you fly with real 2D multi-body Newtonian physics — thrusting across solar systems, swinging around gravity wells for slingshot assists, and establishing stable orbits around planets, moons, and starbases in order to scan, land, or interact.

### What's New in Orbital Mode

- **True 2D Multi-Body Newtonian Flight:** Continuous Velocity-Verlet integration across every star, planet, moon, and station on a 4× expanded solar-system scale (`32,768 OU` rim), with RPG thruster/turning-jet scaling from stripped `0/0` hulls up to maxed `11/8` Flagships.
- **Stable Orbit Capture & Hands-Off Assist:** Match orbital speed to lock into a thruster-free circular orbit before entering planet/station menus, or coast toward a world for gentle hands-off orbit insertion assist.
- **Lambert / Multi-Gravity-Assist (MGA) Autopilot:** Built-in Izzo (2015) 2D Lambert solver and 1-hop / 2-hop patched-conics slingshot planner verified against exact 30 Hz $N$-body rollouts — plotting live dotted trajectories, periapsis markers, future intercept rings, and countdown ETAs across moving orbits.
- **Fly-by-Wire Attitude & Retro Braking:** Sub-degree critically damped RCS rotation, short-tap front retro-jet braking, and hold-to-flip-and-burn deceleration.
- **Lagrange L1 / L2 / L4 / L5 Jump Pockets:** Creep into a planetary L1, L2, L4, or L5 (or lunar L1) gravitational jump pocket — or climb out to the system rim — to jump straight to HyperSpace from deep inside a star system.
- **Solar-Corona & Gas-Giant Fuel Scooping:** Passive solar-wind matter scoops harvest fuel across the system, ramping up dramatically when skimming close to a star's corona or dipping near a gas giant's upper atmosphere with a live HUD scoop-rate readout. Target and enter **Solar Orbit** around any star to deploy the **Dedicated Solar Scoop** (`Enter`: `10s` deploy, turbo refueling while locked in orbit, `15s` undeploy before breaking orbit).
- **HD Vector Precursor Flagship & Tactical Map:** Dynamic 3-regime proximity zoom, procedural planet shadows and lunar eclipses, live vector Flagship rendering reflecting installed modules, and an interactive clickable minimap.

### Orbital Controls Quick Reference

| Input | Action |
| :--- | :--- |
| **Left / Right** | Rotate Flagship (fly-by-wire RCS) — short taps perform fine precision aiming; hold for full turning-jet speed |
| **Up / Thrust** | Fire main drive |
| **Down** | Tap for front retro-jets; hold to flip-and-burn brake; quick second tap after braking/stopping flips 180° at max turn speed (tap again to toggle back; steer with Left/Right to cancel) |
| **Tab / Shift+Tab** | Cycle target forward / backward across the Star, planets, moons, and system rim (works in flight & Orbit/Scan menus) |
| **T** | Toggle **Beam** targeting — continuously locks onto the first body (including the Star) or Lagrange jump pocket directly ahead of your ship's facing |
| **Enter / Space / Fire** | Enter Orbit / Scan when Orbit Locked on a world; deploy/undeploy **Dedicated Solar Scoop** (`10s` deploy / `15s` undeploy) when in Solar Orbit; otherwise engage Autopilot to target |
| **J / Special** | Jump to HyperSpace when Jump Available (L1 / L2 / L4 / L5 pocket or low-gravity rim); else engage Autopilot |
| **M** | Cycle tactical map: `Mini → Max → Mini → Off` |
| **V** | Toggle first-person **Bridge View** / Top-Down orbital camera |
| **- / = / 0** | Zoom camera out / in (full solar system to ship close-up, or Bridge optics); `0` resets to adaptive zoom |
| **Left-Click / Right-Click** | Click any body on map or viewport to target & engage Autopilot; right-click to cancel Autopilot |

### Downloads & Packages

Pre-built drop-in packages (bundled with the matching `0.8.6` base content pack `mm-0.8.6-content.uqm`) are published on the [**Releases**](https://github.com/tikaydaes/UQM-MegaMod/releases) page:

- **Debian / Ubuntu:** `uqm-megamod-orbital_0.8.6-1_amd64.deb` (drop-in replacement for `uqm-megamod`)
- **Arch Linux / AUR:** `uqm-megamod-orbital-git` `.pkg.tar.zst` + `PKGBUILD` / `.SRCINFO` (drop-in replacement compatible with official AUR `uqm-megamod-data` and all `uqm-megamod-addon-*` packs)
- **Linux Universal:** Flatpak (`.flatpak`), Snap (`.snap`), and portable `.tar.gz`
- **macOS:** `.dmg` and `.zip` app bundles for both Apple Silicon (`arm64`) and Intel (`x86_64`)
- **Windows:** Self-contained NSIS installer (`-setup.exe`) and portable `.zip` (`x86_64`)

*(You can still toggle Orbital Mechanics on or off in the MegaMod Setup Menu at any time.)*

---

## Upstream UQM-MegaMod README

![title](https://github.com/JHGuitarFreak/UQM-MegaMod/assets/104330805/d6f09a02-5eec-4bb7-81d6-4e5e049fd856)
___

<h4 align="center">A fork of The Ur-Quan Masters + HD-mod that remasters the HD graphics with a veritable smorgasbord of extra features, options, QoL improvements, and much more...</h4>

<p align="center">

<a href="https://sourceforge.net/projects/uqm-mods/files/MegaMod/0.8.4/">
<img alt="SourceForge Downloads (folder)" src="https://img.shields.io/sourceforge/dt/uqm-mods/MegaMod"></a>
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/pulls">
	<img src="https://img.shields.io/github/issues-pr/JHGuitarFreak/UQM-MegaMod" alt="Pull Requests Badge"/></a>	
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/issues">
	<img src="https://img.shields.io/github/issues/JHGuitarFreak/UQM-MegaMod" alt="Issues Badge"/></a>	
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/graphs/contributors">
	<img alt="GitHub contributors" src="https://img.shields.io/github/contributors/JHGuitarFreak/UQM-MegaMod?color=2b9348"></a>	
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/blob/master/LICENSE">
	<img src="https://img.shields.io/github/license/JHGuitarFreak/UQM-MegaMod?color=2b9348" alt="License Badge"/></a>
	
</br>

<a href="https://sourceforge.net/projects/uqm-mods/files/MegaMod/0.8.4/">
	<img src="https://img.shields.io/github/v/release/JHGuitarFreak/UQM-MegaMod?label=Latest%20release&style=social" alt="Latest release"/></a>	
<a href="https://GitHub.com/JHGuitarFreak/UQM-MegaMod/commit/">
	<img src="https://img.shields.io/github/commits-since/JHGuitarFreak/UQM-MegaMod/0.8.4.svg?style=social" alt="GitHub commits"/></a>	
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/stargazers">
	<img src="https://img.shields.io/github/stars/JHGuitarFreak/UQM-MegaMod" alt="Stars Badge"/></a>	
<a href="https://github.com/JHGuitarFreak/UQM-MegaMod/network/members">
	<img src="https://img.shields.io/github/forks/JHGuitarFreak/UQM-MegaMod" alt="Forks Badge"/></a>	
<a href="https://github.com/aregtech/areg-sdk/watchers">
	<img src="https://img.shields.io/github/watchers/aregtech/areg-sdk?style=social" alt="Watchers"/></a>
	
</p>
<p align="center">

<a href="https://uqm-mods.sourceforge.net/Discord">
	<img src="https://img.shields.io/badge/discord-7289da.svg?style=for-the-badge&logo=discord" alt="discord"></a>

</p>

___

## Changes from the original

The changes are too numerous to list here so I've provided a couple of links to help out in this regard...

The full changelog can be found in the root of this repository: [Changelog](https://github.com/JHGuitarFreak/UQM-MegaMod/blob/0.8.4/MegaMod%20Changelog.txt)

The master list of every change in MegaMod can be found on the main website's [About](https://uqm-mods.sourceforge.net/About) page 

## Install
<p align="center">

<a href="https://sourceforge.net/projects/uqm-mods/files/MegaMod/0.8.4/mm-0.8.4-win32.exe/download">
<img height="38" alt="SourceForge Downloads (folder)" src="https://img.shields.io/sourceforge/dt/uqm-mods/MegaMod/0.8.4/mm-0.8.4-installer.exe?style=for-the-badge&logo=windows&logoSize=auto&label=Windows"></a>


<a href="https://flathub.org/apps/net.sourceforge.uqm_mods.UQM-MegaMod">
<img height="38" alt="Flathub Download" src="https://img.shields.io/flathub/downloads/net.sourceforge.uqm_mods.UQM-MegaMod?style=for-the-badge&logo=flathub&logoSize=auto&label=FlatHub"></a>

</p>

## Compiling

### Requirements

* Environment:
	* Windows 10+ ([MSYS2/MinGW](https://www.msys2.org/) or [Visual Studio](https://visualstudio.microsoft.com/vs/community/) recommended)
	* macOS 10.13+ ([brew](https://brew.sh/) recommended for personal builds)
	* Any modern Linux distribution
* Hard Dependencies
	* [SDL2](https://www.libsdl.org/)
	* [libPNG](http://www.libpng.org/pub/png/libpng.html)
	* [libOGG](https://xiph.org/ogg/)
	* [libVorbis](https://xiph.org/vorbis)
	* [zlib](https://www.zlib.net/)
	* [UQM-MegaMod-Content](https://github.com/JHGuitarFreak/UQM-MegaMod-Content/)
* Optional Dependencies
	* [SDL1](https://github.com/libsdl-org/SDL-1.2) (For systems that do not support SDL2)


> [!IMPORTANT]  
> After downloading or cloning this repository make sure you install the UQM-MegaMod-Content first before trying to run the compiled binary  
 
<details>
<summary>UQM-MegaMod Content</summary>

This process assumes you've downloaded or cloned this repository already.

Download or clone the [UQM-MegaMod-Content](https://github.com/JHGuitarFreak/UQM-MegaMod-Content/) repository and copy *all* the files within the content repository into the `UQM-MegaMod/content` folder of your downloaded or cloned UQM-MegaMod repository.

It should look like this: 

![Content Repo Preview](https://github.com/JHGuitarFreak/UQM-MegaMod/assets/104330805/9da1969c-a514-45fd-8826-842a1f256fd5)

</details>


<details>
<summary>Windows 10+</summary>

#### Visual Studio 

I've made this process super easy, as long as you have Visual Studio 2008 or Visual Studio 2015-2022.  
For Visual Studio 2008 the solution file is under `UQM-MegaMod/build/msvs2008` for Visual Studio 2015-2022 the solution file is under `build/msvs2019`  
Just load up the solution file and compile away.

Once the build is complete you'll either have a `UrQuanMasters.exe` or `UrQuanMastersDebug.exe` in the root directory that you can run directly.

If you get a message about missing .dll files they can be found in the `UQM-MegaMod/dev-lib/lib` directory.
Copy them to the root UQM-MegaMod directory.  
The .dll are as follows:

	libpng16.dll
	ogg.dll
	OpenAL32.dll
	SDL2.dll
	vorbis.dll
	vorbisfile.dll
	wrap_oal.dll
	zlib1.dll

#### MSYS2

Make sure you've installed all the necessary packages by executing these two commands in the MSYS2 bash:

	pacman -Syuu

then

	pacman -S make pkg-config mingw-w64-i686-gcc mingw-w64-i686-libogg \
		mingw-w64-i686-libpng mingw-w64-i686-libsystre \
		mingw-w64-i686-libvorbis mingw-w64-i686-SDL2 mingw-w64-i686-zlib

Start a MSYS2 MinGW 32-bit bash, `cd` to the UQM-MegaMod directory, then execute this command: 

	./build.sh uqm -j

When executing this command for the first time you'll come to a configuration screen where you can select a few developer-centric options.
Just hit enter and UQM will start building. It'll take awhile and you'll see a few scary warnings but everything should build fine.

Once the build is complete you'll either have a `UrQuanMasters.exe` or `UrQuanMastersDebug.exe` in the root directory that you can run directly.

If you get a message about missing .dll files they can be copied to the root directory via running the `msys2-depend.sh` bash script like so:

	./msys2-depend.sh

Note though that this script does not work for Visual Studio compiled binaries.

</details>

<details>
<summary>Linux</summary>

On Debian based distros it's fairly simple, just install the following packages:  

	sudo apt-get install build-essential libogg-dev libpng-dev \
			libsdl2-dev libvorbis-dev libz-dev

Then when those have finished installing you can either clone the repository or download the source tarball and extract it wherever you like, taking note of where it is.

`cd` to the UQM-MegaMod directory, then execute this command: 

	./build.sh uqm -j

When executing this command for the first time you'll come to a configuration screen where you can select a few developer-centric options.
Just hit enter and UQM will start building. It'll take awhile and you'll see a few scary warnings but everything should build fine.

Once the build is complete you'll either have a `UrQuanMasters` or `UrQuanMastersDebug` binary in the root directory that you can run directly.

</details>

<details>
<summary>macOS</summary>

Install Xcode from the App Store, and then when you run it the first time make sure to install "Additional components".  
You can then install brew from https://brew.sh and then use it to install your requirements from the Terminal:

	brew install libogg libpng libvorbis sdl2


Then when those have finished installing you can either clone the MegaMod repository or download the source tarball and extract it wherever you like, taking note of where it is.

`cd` to the UQM-MegaMod directory, then execute this command: 

	./build.sh uqm -j

When executing this command for the first time you'll come to a configuration screen where you can select a few developer-centric options.
Just hit enter and UQM will start building. It'll take awhile and you'll see a few scary warnings but everything should build fine.

Once the build is complete you'll either have a `UrQuanMasters` or `UrQuanMastersDebug` binary in the root directory that you can run directly.

</details>

___

> [!CAUTION]
> ### Mod Compatibility
>
> MegaMod is not compatible with any other mods nor are they compatible with MegaMod.
MegaMod is completely independant from Core UQM, HD-Mod, HD-Remix, Crazy Mod, Balance Mod, Extended, or any other mods.
As such MegaMod has its own packages and add-ons.
>
> For example the HD-Mod add-on package `hires4x.zip` is not compatible with MegaMod as MegaMod has its own HD package currently named `mm-0.8.4-hd-content.uqm`.
>
> And as MegaMod is not compatible with any other mods, do not install it over any existing UQM installations.
>
> All MegaMod compatible add-ons and content can be found on the main website's Download page: https://uqm-mods.sourceforge.net/Download

___

## Contributors

Me (JHGuitarFreak), SlightlyIntelligentMonkey, Volasaurus, Ala-lala, Kruzenshtern, Taleden, Jordan Lo, Tarponpet, and King Duncan.

The main menu music for the MegaMod is brought to you by...
* Saibuster A.K.A. Itamar.Levy: https://s3.amazonaws.com/starcontrol/files/fan/music/Various/saibuster-hyprespace.mp3
* Mark Vera A.K.A. Jouni Airaksinen: https://www.youtube.com/watch?v=rsSc7x-p4zw
* Rush AX: https://s3.amazonaws.com/starcontrol/files/fan/music/Rush/HSpace%20Rush%20MIX.mp3

And the default Super Melee menu music is by Flashira Nakirov.
