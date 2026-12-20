# wine-audioswitch

A NotProton plugin that makes Wine games follow the macOS output device.

Wine binds a game's sound to the device that was the default when the game started.
Switch to headphones, or lose your AirPods, and the game goes silent until you restart
it. With this plugin the sound moves to the new device.

Works with NotProton's CrossOver runners (Rosetta and FEX). Does not work with
CrossOver.app, which blocks injected libraries.

## Install

1. Download the zip from the
   [latest release](https://github.com/cytsai1008/wine-audioswitch/releases/latest) and
   unzip it.
2. In NotProton, click **Open Plugins Folder**, and copy `wine-audioswitch.dylib` and
   `wine-audioswitch.conf` into it. Put the two files directly in the folder, not in a
   subfolder.
3. In Steam, right-click the game, choose **Properties**, go to **Compatibility**, and
   turn on **Follow the macOS output device** under **Developer**. It is off by
   default, for each game.

The switch is stored in the game's Steam launch options, as the dylib's path:

```
NOTPROTON_PLUGIN_LIBS='/Users/<you>/Library/Application Support/notproton/plugins/wine-audioswitch.dylib' %command%
```

### Limits

- Every game sound follows the macOS default output. A game's own choice of output
  device is ignored.
- The microphone is not moved.

## Development

### Build and test

Needs the Xcode command line tools.

```sh
make           # wine-audioswitch.dylib, universal (arm64 + x86_64), ad-hoc signed
make test      # tests with a fake winecoreaudio.so, native and under Rosetta
make install   # copies the dylib and the .conf into NotProton's plugins folder
```

`make test` needs a second output device, and plays only silence.

To check that the patch finds the imports of a real Wine build:

```sh
WINE_AUDIOSWITCH_DEBUG=1 test/run ./wine-audioswitch.dylib \
  "$HOME/Library/Application Support/notproton/runners/<runner>/CrossOver/lib/wine/aarch64-unix/winecoreaudio.so"
```

It should print `patched 4 imports of winecoreaudio.so`.

### How it works

The dylib patches four imports of Wine's `winecoreaudio.so`:

- `AudioUnitSetProperty`: opens each output unit on the current default device.
- `AudioOutputUnitStart` / `AudioOutputUnitStop`: track whether Wine wants the unit running.
- `AudioComponentInstanceDispose`: waits for a move in progress before Wine frees the unit.

When the default output changes, each output unit is stopped, moved to the new device,
and started again.

NotProton loads plugins with `DYLD_INSERT_LIBRARIES` on Rosetta runners, but with
`dlopen` on FEX runners, where dyld interposing does not apply. So the dylib rewrites
the import slots (`__got`) of `winecoreaudio.so` itself when that library loads.

### Using a different dylib path

The `.conf` must be in the plugins folder. The dylib can be anywhere: set `requires` to
its path. For example, to load it from this checkout so that `make` takes effect at the
next launch:

```ini
requires = ~/Documents/GitHub/wine-audioswitch/wine-audioswitch.dylib
```

- `~/` and `$HOME/` mean your home folder. A path that does not start with `/` is also
  read from your home folder.
- Spaces are fine; do not add quotes. A path with `:` is refused.
- You can list up to four `requires` lines. NotProton uses the first file that exists.

After you change `requires`, turn the switch off and on again in each game's Steam properties.
The switch saves the old path in `NOTPROTON_PLUGIN_LIBS`, and the plugin stays off
until the saved path matches.

### Debugging

Add `WINE_AUDIOSWITCH_DEBUG=1` to the launch options. The plugin then logs to
`~/Library/Application Support/notproton/launchers/<appid>/notproton-wine.log`:

```
wine-audioswitch: patched 4 imports of winecoreaudio.so
wine-audioswitch: unit 0xc540ef21 opens on device 139 (Wine asked for 62)
wine-audioswitch: unit 0xc540ef21 moved from device 139 to 62 (set 0, init 0)
```

NotProton's own log is `steamapps/compatdata/<appid>/notproton-run.log`. When the
plugin loads, it has the line `NOTPROTON_AUDIOSWITCH will be loaded from ...`. If
NotProton rejects the `.conf`, it has a line with `refused` and the reason.

## License

MIT
