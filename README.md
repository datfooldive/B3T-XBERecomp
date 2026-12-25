# Burnout 3: Takedown - XBE Recomp

An unofficial native PC port of the original Xbox version of Burnout 3: Takedown, with extended graphics options, keyboard and mouse support, and quality-of-life enhancements.

This port was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) tool.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation

- Put your game files in the `assets` folder as an `.iso` or extracted data files with `default.xbe`.
- Run `B3T.exe`. The first start compiles the game's code for your PC; this only happens once.
- Press `F10` in-game to open the Settings menu. Settings are saved to `settings.toml` beside the exe.

## Features

### Display
- Widescreen support
- Fullscreen, Borderless, and Windowed modes
- Custom resolutions
- V-Sync, HDR Output, and FPS Counter
- Frame Rate Limit

### Graphics
- Direct3D 11, Direct3D 12, and Vulkan renderers
- Internal Render Resolution scaling
- Anti-Aliasing
- Scaling Filter and Sharpness
- Anisotropic Filtering
- Motion Blur toggle
- Custom Textures and Texture Dumping

### Audio
- Automatic, Stereo, Surround, and Mono output modes

### Controls
- **Keyboard & Mouse**: Driving controls and mouse menu navigation
- **Controller**: Supports Xbox, PlayStation, Switch, and generic DirectInput controllers with hot plugging and rumble

### Race
- Third-Person Rear View
- Horn Sound (H key or left stick click)
- Headlights: Off, With Horn, or Always
- Disable Crash Camera
- Speed Unit: Original, km/h, or mph
- Distance to Rivals and AI Driver Names

### General
- Skip Intros
- Skip Movies
- System Link host address configuration

### Cheats
- Unlock All Events
- Unlock All Cars

### Miscellaneous
- **Mods**: Files in a `mods` folder beside `B3T.exe` replace the game's files of the same path, for example `mods\pveh\COMP\Car1.bgv`. Turned on and off with Mods Folder in the settings, from the next time the game loads the file.
- **Boot Splash**: Place a `splash.png` or `splash.bmp` beside `B3T.exe` to display a splash screen at launch.

## System Requirements

### Minimum
- **OS**: Windows 10 64-bit
- **GPU**: Direct3D 12, Direct3D 11, or Vulkan 1.3 capable GPU

## Building

### 1. Clone the Repository
Clone this repository using [Git](https://git-scm.com/).

### 2. Add the Required Game Files
Place your extracted game data files in the `assets` folder. `default.xbe` must be there, with the game's folders beside it.

### 3. Install Dependencies
Install Visual Studio 2022 with **Desktop development with C++**, **C++ Clang tools for Windows**, and **C++ CMake tools for Windows**.

### 4. Build the Project
Run `build.bat`. The first build recompiles the game and takes a while. The exe is written to `out\build\release`.

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp), the recompiler and runtime this is built on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay, and [SDL](https://github.com/libsdl-org/SDL) for the window, input, and controllers.
