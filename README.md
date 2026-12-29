# 8-Rack

**by nocolorsleft**

Eight effects in one insert slot. 8-Rack is a free, open source effect plugin for Akai MPC standalone that loads up to
eight other VST2 effect plugins and plays them in series.

![The chain](docs/chain.png)
![The bands](docs/master.png)

## What it does

* Loads up to eight installed third-party MPC effect plugins, one after the other, in a single insert slot
* Change the order while the loop is playing
* On/off, dry/wet and level for every slot
* Multiband: every slot works on the full signal or only on LOW, MID or HIGH. One pair of crossover frequencies for the
  whole rack
* Knobs for the first 128 parameters of every effect, on the touch screen and on the Q-Links. The effect's own screen
  reaches up to 1024
* Everything is saved with the project. If an effect is missing later, its settings are kept
* An effect that crashed the MPC while it was loading is blocked at the next start
* Shows the original screens of your installed effects, copied on the MPC itself

## What it does not do

* It has no effects of its own. You need other MPC effect plugins (`VST2 Plugins`)
* It does not load the built-in Akai and AIR effects, and no instruments
* It cannot protect the MPC from a faulty effect. All plugins run inside the MPC software, a crash of one takes it down
* The knobs always belong to the selected slot. Automation of a knob therefore controls whatever slot is selected.
  On/off, dry/wet, band and the crossovers are safe to automate
* Eight effects need the computing power of eight effects

## Requirements

* A 64-bit MPC (MPC Live III, MPC XL) with MPC OS 3.10.1 or newer
* **Tested only on an MPC Live III with MPC OS 3.11.** The MPC XL should work, nobody has tried it yet
* Not for the 32-bit models (MPC X, X SE, Live, Live II, One, One+, Key 37, Key 61, Force), and of no use on the MPC Sample

This is a public beta. Save your projects, and try it before you take it on stage.

## Install

You need the file `8-Rack-<version>.zip` from the releases, not the source code.

1. On the MPC: Preferences > Enhancements (Beta), switch on *Enable Enhancements* and *External Plugin Support*.
2. Unzip the file on your computer and connect the MPC drive, SD card or USB drive.
3. Is there a folder `VST2 Plugins` at the top level of the drive?
   * **Yes:** open the folder `VST2 Plugins` from the zip and copy only the folder inside it,
     `nocolorsleft - VST - 8-Rack`, into the `VST2 Plugins` of the drive
   * **No:** copy the whole folder `VST2 Plugins` from the zip to the top level of the drive
4. Eject the drive and restart the MPC. 8-Rack is in the effect list of an insert slot.

> **Never replace the `VST2 Plugins` folder of your drive.** If your computer asks whether to replace it, cancel. On a
> Mac, "Replace" deletes every other plugin in it.

Do not rename the folders. To update, delete the old folder `nocolorsleft - VST - 8-Rack` and copy the new one. Your
projects keep their chains, the screens are copied once more. To uninstall, delete the folder. Third-party plugins are not
supported by Akai or inMusic.

## First start: let 8-Rack read the screens of your plugins

8-Rack comes without the artwork of other makers. It reads the original screens of your installed effects on your MPC and
copies them into its own folder. You have to do this once:

1. Put 8-Rack into an insert slot. It starts to copy by itself, the display on **CHAIN** counts the screens.
2. Wait until the display says **SCREENS READY**. With 45 effects this took about 30 seconds on an MPC Live III.
3. **Remove 8-Rack from the insert slot and insert it again.** Or save your project and load it again. Closing and opening
   the screen of 8-Rack is not enough: the MPC reads the screens only when 8-Rack is inserted.
4. Load an effect and open **EFFECT**. There is its original screen.

**Large screens come later.** The MPC builds every screen again each time you open 8-Rack, and a few effects have screens
so large that opening would take seconds. The display then says, for example, *41 screens, 4 more when used*. Load such an
effect once, wait for SCREENS READY, remove 8-Rack and insert it again. From then on its screen is always there. Each of
them makes opening 8-Rack a little slower. To go back, delete `Content/screens.used` in the folder of 8-Rack.

**After installing, updating or removing effects** 8-Rack reads the screens again by itself the next time you insert it.
Wait for SCREENS READY, then remove it and insert it again.

## Use

* **CHAIN:** tap an empty slot to choose an effect. Tap a slot to select it, the knobs below belong to it
* **EFFECT:** the effect's own screen. Effects that cannot show theirs here have their knobs on this page
* **EFFECT 9+:** pages 9 and up of effects with more than eight pages. Only there when you have such an effect
* **CONTROLS:** all knobs of the selected effect, 16 per page
* **MASTER:** drag the two crossovers, choose the band of every slot

**Q-Links:** touch a knob or fader and the Q-Links move to its group of four, or step through the groups with the Q-LINK
button. On CHAIN these are the first eight knobs of the effect, then dry/wet of slots 1 to 4 and 5 to 8. On MASTER they
are the crossovers and the bands. An orange frame shows the active group.
While the effect list is open the Q-Links are locked and show "locked", so nothing in the chain moves while you choose.
Automation of dry/wet and of the first eight knobs waits as well. The list closes by itself after a minute without a tap.

**Known issue:** the orange Q-Link frame stays visible over the effect list. It has no function there and does no harm.

## More about the screens

The effects themselves are only read, never changed. The MPC keeps all the pictures in its memory. To save some, 8-Rack
stores knobs with many steps with fewer of them, and a picture that several effects share only once. With 41 screens on an
MPC Live III, inserting 8-Rack takes about three to four seconds and opening it again one to two.

Not every screen can be shown inside 8-Rack, and very large ones may not fit into the memory. Those effects show their
knobs instead. `8-Rack-Log.txt` lists them with the reason. If the MPC goes down shortly after new screens were added,
8-Rack takes them away at the next start and then uses half the memory for them.

The artwork belongs to its makers. Do not pass on an 8-Rack folder that has been used on an MPC.

## When something goes wrong

* `8-Rack-Log.txt` at the top level of the drive says which effects were found and loaded. Please attach it to a report
* `8-Rack-Blocked.txt` lists blocked effects. Delete a line, or the file, to try again. Switching the MPC off while an
  effect is being loaded looks like a crash too

## Build

Needs the [MPC Plugin Builder SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) 1.2, Python 3 and zig:

    plugin/build.sh <path to the SDK>
    tests/run.sh <path to the SDK>

The tests run on macOS and Linux, `tests/linux.sh` runs them in Docker. `host-core/` is the host without any MPC
specifics, `plugin/` is the MPC plugin. The parameter order is fixed: add new ones only at the end.

## License

GPL-3.0-or-later, with an additional permission to load effects under any license. The name and the logo of
nocolorsleft are not included. See `LICENSE`, `LICENSE-EXCEPTIONS.md` and `THIRD-PARTY.md`.

VST is a trademark of Steinberg Media Technologies GmbH. MPC and Akai Professional are trademarks of inMusic Brands, Inc.
This project is not connected with either of them.
