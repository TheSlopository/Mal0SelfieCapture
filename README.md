# Mal0SelfieCapture

An SKSE plugin that lets [Mal0](https://www.nexusmods.com/skyrimspecialedition/mods/199596)
(by Scragboy) take real selfies on game versions her own picture code doesn't support.
Mal0's selfies render a second view of the world through renderer internals that were only
worked out for Skyrim 1.6.1170. On any other version she plays the whole scene, but no picture
is taken.

This plugin doesn't change any of Mal0's files. It reads her log (`SKSE\Mal0.log`). When her pose
settles, the log gives her camera's spot and lens. The plugin then:

1. switches the game to the free camera, hides the HUD and her floating camera prop
2. puts the camera on her spot, aimed at her, with her lens (the console's `fov` number)
3. waits a few frames, then writes the frame as a PNG
4. puts the camera, FOV and HUD back

Pictures go to `Documents\My Games\Skyrim Special Edition\Screenshots\Mal0` (see the ini).
On 1.6.1170 the plugin does nothing, since Mal0 takes the picture herself there.

Unlike her own pictures, these have no photo finish and don't appear on her loading screens,
and the camera visibly jumps to her for a moment.

## Requirements

- SKSE64, Address Library for SKSE Plugins
- Mal0 (UBE Mal0 Follower) 4.20.x; the plugin reads her log's wording

## Build

GitHub Actions (`Build` workflow, run by hand or by pushing a `v*` tag). CommonLibSSE-NG is
pinned to its v19.0.0 release, so CI links the prebuilt bundle instead of compiling it.

## License

GPL-3.0-or-later. It links CommonLibSSE-NG (GPL-3.0-or-later with a Modding Exception,
https://github.com/alandtse/CommonLibSSE-NG). Mal0 and all her assets belong to her author.
