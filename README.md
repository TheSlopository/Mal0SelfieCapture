# Mal0SelfieCapture

An SKSE plugin that lets Mal0 from
[UBE Mal0 Follower](https://www.nexusmods.com/skyrimspecialedition/mods/199596) take real selfies
on game versions her own picture code doesn't support. Her picture code only works on 1.6.1170;
on other versions she plays the whole selfie scene, but no picture is saved.

It should work on any SE or AE version that SKSE and Address Library support, but so far it has
only been tested on 1.5.97.

It doesn't change any of Mal0's files. When her selfie pose settles, the plugin briefly moves the
game camera to where her camera is, takes the picture, and puts everything back. The files go where
Mal0 puts her own, so her loading screens and toast pick them up:

I currently have a **working renderer patch for 1.5.97** that restores the full function with zero jank, 
but due to nexus rules I'm unsure if I can post it there so for now **it's avaiable on it's [public repo](https://github.com/TheSlopository/Mal0RendererPatch)**.

| File | Where |
|---|---|
| Picture (PNG) | Game folder, same as other screenshots and named according to skyrim.ini |
| thumbnail | `Documents\My Games\Skyrim Special Edition\Mal0\thumbs\` |
| loading-screen texture | `Data\textures\Mal0\Selfies\` |
| entry in her list | `Documents\My Games\Skyrim Special Edition\Mal0\selfies.json` |

Her own settings still apply (saving pictures, toast, loading screens). On 1.6.1170 the plugin
does nothing. It also turns itself off when the renderer patch above is installed and working, so you
can keep both.


## Requirements

- Skyrim SE or AE (tested on 1.5.97)
- SKSE64
- Address Library for SKSE Plugins
- UBE Mal0 Follower with Mal0.dll 4.20.0 to 4.37.0 (the plugin reads her log, `SKSE\Mal0.log`)

## Install

Install the archive with your mod manager. Settings are in `SKSE\Plugins\Mal0SelfieCapture.ini`.

## Known limits

- Pictures might look a bit different from the original mod, but it's hard to tell.
- The camera visibly jumps to her for a moment while the picture is taken.
- If her tilted shots lean the wrong way, set `iTiltDirection=-1` in the ini.

## Building

GitHub Actions builds it (`Build` workflow, run by hand or by pushing a `v*` tag). CommonLibSSE-NG
is a submodule pinned to v19.0.0.

## Credits and license

- Mal0 and all her assets belong to UBE Mal0 Follower's author; her model is by Scragboy.
- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) by alandtse and contributors.
- [SKSE64](https://skse.silverlock.org/) by the SKSE team (ianpatt, behippo, purple pillow, Silverlock).
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444) by meh321.
- Written with Claude (Anthropic).

GPL-3.0-or-later, since it links CommonLibSSE-NG.
