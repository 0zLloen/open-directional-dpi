# Glorious Series One Pro stock-firmware patch (`adapters/glorious-cm2856/`)

Adds Open Directional DPI to the Glorious Series One Pro (Compx CM2856: nRF52840 + PAW3370) running stock firmware `CM2856_Mouse_USB v1.00.00`. The build appends the patch code to the stock image, redirects four stock call sites to it (boot, the vendor Feature-report handler, two sensor reads) and replaces the sensor DPI writer instruction and the two 2.4 GHz reply-length reads; it asserts that every other byte equals the stock image. Profiles arrive as an HID feature report, over the cable or through the 2.4 GHz receiver, and can be saved to flash.

Status (2026-11-26): build `21ea252` (cable and 2.4 GHz receiver) and the 2026-11-19 LED-chord fix build (cable) are verified on a retail mouse ([Verified on hardware](#verified-on-hardware)). Nothing has been run on Windows or macOS ([Not yet tested on hardware](#not-yet-tested-on-hardware)).

| File | |
| :--- | :--- |
| `stock_ddpi_patch.c`, `stock_ddpi_patch.ld` | The patch and its linker script (`make check` compiles and links them) |
| `build_and_verify_patch.py` | Builds the `.hex` and the patch file and runs the 11 Unicorn tests; needs your stock image |
| `apply_patch.py` | Patch file + your stock `.hex` -> flashable `.hex`, without the ARM toolchain |
| `test_apply_patch.py` | The patch file and `apply_patch.py` on a synthetic image (no vendor bytes; runs in CI) |

The Compx USB flasher (`compx_usb_flasher.py`), `compx_hex_tool.py` and the reverse-engineering notes for this mouse are in [mouse-firmware-re](https://github.com/0zLloen/mouse-firmware-re). Clone it next to this repo, or point `COMPX_TOOLS` at its `platforms/compx-nrf52/tools`.

Porting the patch to another stock firmware: [`docs/porting-checklist.md`](../../docs/porting-checklist.md).

## Never publish the built image

- Never publish or commit the built `.hex` / `.bin`, or any other vendor image (repo, release, issue or discussion): it contains Glorious's firmware. Everyone builds it from their own stock image.
- The one build output that may go on a release is `adapters/build/OpenDDPIv1-patch.json`. It holds only the bytes this project wrote (hook instructions and patch code; the build asserts that every other byte equals the stock image).
- `apply_patch.py` turns it plus your own stock image into the flashable `.hex` (see [Windows and macOS](#windows-and-macos-untested)).

## Get your stock image

Decode the official package into `adapters/stock/`:

```bash
compx_hex_tool.py decode --target mouse -o adapters/stock/CM2856_Mouse_USB_v1.00.00_20220810.bin <official CM2856_Mouse_USB_v1.00.00_20220810.hex>
```

- The official package is no longer downloadable from Glorious. Its SHA-256 is in mouse-firmware-re (`devices/glorious-series-one-pro/device.yaml`).
- No package? On a mouse still on stock v1.0.0.0, dump it and build from the dump (the official `.hex` works the same way):

  ```bash
  compx_usb_flasher.py dump --out mine.hex
  python3 adapters/glorious-cm2856/build_and_verify_patch.py --stock-hex mine.hex
  ```

- The build refuses any stock image whose decoded SHA-256 is not `e50510e0eb213e69d62a088d6f5b792fb88b0f3dc56d3c9c21dd0ca8b6e892be`.

## Build

- `make -C adapters/glorious-cm2856 check` only compiles and links the patch.
- `python3 adapters/glorious-cm2856/build_and_verify_patch.py` writes the flashable `adapters/build/CM2856_Mouse_USB_v1.00.00_OpenDDPIv1.hex` and the patch file `OpenDDPIv1-patch.json`.
- It needs the stock image, `compx_hex_tool.py`, `arm-none-eabi-gcc` (or `CROSS=<prefix>`, as for make) and unicorn (`pip install unicorn`), and exits non-zero if any of them is missing.

Checked against the real stock image (2026-11-13): all four hook sites, the sensor DPI writer instruction at `0x17864` and both 2.4 GHz length reads match the expected stock code, and the 11 Unicorn emulation tests pass. They include the 2.4 GHz relay, the 64-byte reply cap, a second identical `SAVE_FLASH` that skips the page erase, the idle reset of the direction estimator after 50 sensor-read ticks, and a DPI-shift press and release (test 11).

## Flash and go back to stock

Verified on Linux with hidraw. Windows and macOS: see [Windows and macOS (untested)](#windows-and-macos-untested).

```bash
compx_usb_flasher.py dump --out backup.hex
compx_usb_flasher.py flash --firmware-hex adapters/build/CM2856_Mouse_USB_v1.00.00_OpenDDPIv1.hex
```

To go back to stock, flash the official `.hex` the same way (verified, see [Retail mouse](#retail-mouse)). Stuck in the bootloader: see [Recovery](#recovery).

What the bootloader does with a flash (its code was read from a unit on 2026-11-19, [mouse-firmware-re `bootloader-protocol.md` section 3](https://github.com/0zLloen/mouse-firmware-re/blob/main/platforms/compx-nrf52/bootloader-protocol.md)):

- It writes the image to a second copy at address + `0x47800` and replaces the running application only at `Exit`. An interrupted flash leaves the old application in place; `Erase` changes no flash.
- That second copy overlaps the saved profile page `0x7E000`, so images must end at or below `0x36800`; the flasher refuses longer ones. The patch's linker region ends at `0x1E000`.
- The backup (`dump`) is what the bootloader returns for `0x6000..0x4D7FF`: its second copy, which equals the application after a completed flash and also holds the saved profile at offset `0x36800`.

## Load a profile (`tools/odd_profile.py`)

```bash
python3 tools/odd_profile.py load profile.json --save
```

- `profile.json` is the JSON from `calibrate.html` or `calibration/cli.ts`. `info` shows the current DPI and profile; `export` and `reset` do what they say.
- Calibrating? Turn the curve off first: `python3 tools/odd_profile.py reset` (RAM only), or **Turn curve off for calibration** in `calibrate.html`.
- It needs access to the mouse's hidraw node: install mouse-firmware-re `devices/glorious-series-one-pro/udev/70-glorious-series-one-pro.rules` (cable, receiver and bootloader), or run it as root.
- `--device /dev/hidrawN` only picks among supported nodes; any other node is refused.
- It works over the cable and through the 2.4 GHz receiver ([below](#through-the-24-ghz-receiver)).
- From the browser: **Send to mouse** in `calibrate.html` (WebHID, Chrome or Edge) sends the profile calibrated in that page, and **Save on mouse** keeps it ([Windows and macOS](#windows-and-macos-untested); not yet tested on hardware).

### Backends

- `hidraw` (Linux default, standard library) and `hidapi` (Windows and macOS default; `pip install hidapi`).
- On Linux, `--backend hidapi` loads cython-hidapi's `hidraw` module, never its libusb `hid` module, which detaches the kernel driver from the interface while it is open.
- With hidapi it picks the collection with usage page `0xFFFF`, usage `0` (interface 2, the node the hidraw backend picks; interface 1 also has vendor collections, which Windows lists as devices of their own).
- Feature reports go out as 65 bytes (report ID `0` + 64), and the report-ID byte hidapi puts first in replies is dropped. Windows needs exactly these full-length buffers.
- Only checked against fakes (`tools/test_odd_profile.py`, 2026-11-13).

`odd_profile.py` also loads profiles onto QMK boards over raw HID: see [`adapters/qmk/README.md`](../qmk/README.md#hid-protocol-over-raw-hid-via-vial).

## Through the 2.4 GHz receiver

- `odd_profile.py` works through the receiver (`258a:2031`, verified 2026-11-13: info, load, save, export, reset; the receiver's own queries still answer normally afterwards).
- A profile saved through the receiver survived switching the mouse off and on (2026-11-13, build `21ea252`).
- The receiver path needs a patch build with the 2.4 GHz relay (commit `505404c` / PR #6 or later). Older builds get "no DP01 stamp through the receiver" from `odd_profile.py`.
- **Send to mouse** in `calibrate.html` ([above](#load-a-profile-toolsodd_profilepy)) goes through the receiver with the same envelope (not yet tested on hardware).

### Link wait and retry

- Through the receiver, requests failed with `0xA4` while the mouse was still or only scrolling, and worked while it moved (retail mouse, 2026-11-13; cause unknown). Cold connects also show a stock connect race / half-link (`0x89` can briefly read `01` and drop back `00` ~462 ms later, Verified 2026-11-26; mouse-firmware-re `platforms/compx-nrf52/radio-protocol.md` §3.3).
- So `odd_profile.py`, `calibrate.html` and the `integrations/openmouse` client ask the receiver before every relayed request whether it can reach the mouse (the receiver's own link-state query `0x89`; both `01` linked and `00` unlinked Verified on hardware).
- With no link they ask you to move or click the mouse and wait up to 15 s. A request that still ends in `0xA4` is sent once more, except `SIMULATE_DELTA` ([`spec/hid-protocol-v1.md`](../../spec/hid-protocol-v1.md) §2.3).
- They also retry once immediately (except `SIMULATE_DELTA`) if the receiver's downlink sequence-62 wrap bug (`R[8] = 62 -> 0`, Verified on hardware 2026-11-26) overwrites bytes `0..7` of the reply buffer with `A1 00 00 00 00 00 00 00`.
- Nothing changes on the cable.
- Checked against fakes; not yet run end-to-end on hardware.

The radio link itself stays as stock. Changing it would need new receiver firmware (the receiver has never been flashed and its bootloader is untested) or a reimplementation of Compx's radio protocol (now documented in mouse-firmware-re `platforms/compx-nrf52/radio-protocol.md` §7).

## Windows and macOS (untested)

Nothing in this section has been run on Windows or macOS yet (2026-11-13). The prebuilt patch file and `apply_patch.py` were checked on Linux, `odd_profile.py` with hidapi only against fakes.

There are two ways in: `apply_patch.py`, the flasher and `odd_profile.py` through hidapi (the steps below), or **Send to mouse** in [`calibrate.html`](https://0zlloen.github.io/open-directional-dpi/) (WebHID, Chrome or Edge; see [Load a profile](#load-a-profile-toolsodd_profilepy)). The OpenMouse app does not include the client in `integrations/openmouse` yet.

1. Install Python 3.10 or later (python.org; on Windows tick "Add python.exe to PATH"), then the PyPI package `hidapi`: `python -m pip install hidapi` (Windows: `py -m pip install hidapi`). Not the package named `hid`, a different library; `odd_profile.py` refuses it. No udev rules or root access are needed on these systems.
2. Get this repo and [mouse-firmware-re](https://github.com/0zLloen/mouse-firmware-re) side by side (`git clone` both into the same folder), or set `COMPX_TOOLS` to mouse-firmware-re's `platforms/compx-nrf52/tools`. Its `compx_usb_flasher.py` needs a version with `--backend hidapi`, the default there off Linux.
3. **`compx_usb_flasher.py` (steps 3 and 5) is untested on Windows and macOS; dump and flash from Linux if you can.** Both commands switch the mouse into its bootloader (`258a:2103`), where the flasher's hidapi backend looks for the collection with usage page `0xFFFF`, usage `0`. The bootloader's report descriptor has that pair (read on Linux, 2026-11-18), but no hidapi run has confirmed Windows or macOS list it that way. If they do not, the flasher writes nothing and says so; the way back is the Linux command in [Recovery](#recovery) or the official updater.

   Back up the mouse (from the repo root; `py` instead of `python` on Windows):

   ```text
   python ../mouse-firmware-re/platforms/compx-nrf52/tools/compx_usb_flasher.py dump --out backup.hex
   ```

   The dump is your backup and, without the official `.hex`, your stock image.
4. Apply the patch. `apply_patch.py` is safe to run anywhere. Download `OpenDDPIv1-patch.json` from this repo's GitHub release. It has no stock bytes, so you also need your own stock image: the official `CM2856_Mouse_USB_v1.00.00_20220810.hex`, or the step 3 dump of a mouse still on stock v1.0.0.0 (pass the official `.hex` to `--stock-hex` instead if you have it):

   ```text
   python adapters/glorious-cm2856/apply_patch.py --stock-hex backup.hex --patch OpenDDPIv1-patch.json -o OpenDDPIv1.hex
   ```

   `apply_patch.py` refuses a stock image whose decoded SHA-256 is not the patch file's (`e50510e0...`), and writes nothing unless the patched image matches the patch file's SHA-256, the image the Linux build checked in Unicorn. Checked on Linux (2026-11-13): from the official `.hex` and from a retail dump it wrote the build's `.hex` byte for byte (image SHA-256 `34d827d5...`, the hardware-verified build `21ea252`), and it refused a stock image with one changed byte and a patch file with one changed digit.
5. Flash (from Linux for now, see step 3):

   ```text
   python ../mouse-firmware-re/platforms/compx-nrf52/tools/compx_usb_flasher.py flash --firmware-hex OpenDDPIv1.hex
   ```

   To go back to stock, flash the official `.hex` (verified on Linux, see [Flash and go back to stock](#flash-and-go-back-to-stock)).
6. Profiles: `python tools/odd_profile.py info`, `load profile.json --save`, `export`, `reset`, as on Linux; hidapi is the default backend there. `--device` takes the path it lists when several devices are found.

## How the patch follows the mouse

### Idle-reset clock

- The patch resets the direction estimator after the profile's idle gap (default 50 ms). It counts stock sensor-read calls as milliseconds: one per 1 ms TIMER1 tick while the mouse is still (from the stock disassembly).
- Verified on the cable (2026-11-13, `21ea252`): with the mouse still, the clock in `GET_CAPABILITIES` bytes `20..23`, read once a second for 12 s, ran at 1000.0 ticks/s. The reset itself is checked in Unicorn (test 10).
- Verified over 2.4 GHz (2026-11-17, `21ea252` through `258a:2031`): across 8 samples (`6.794 s`) with the mouse still (`0` motion reports), the clock counted `6,793` ticks (`999.9` ticks/s; `1,000` ticks/s on consecutive `1.000 s` intervals).
- `505404c` has no idle reset.

### DPI tracking and DPI shift

- A profile with `onlyAtBaseDpi` applies only while the sensor runs at its `baseDpi`. The patch records the DPI the stock firmware writes to the sensor (a hook on the stock sensor DPI writer instruction at `0x17864`, which every DPI path calls), so a held DPI-shift key turns the curve off.
- The stock DPI-shift mechanism itself (group 3 `0x00` key assignment `07 01 05 ...`) is Verified on a retail mouse (2026-11-26: `1600 -> 400 -> 1600`); Hook 4 (`sensor_dpi` during a held DPI shift, builds after `56afbb4`) is checked in Unicorn (test 11) and not yet verified live on hardware with a held shift key. Up to `56afbb4` the patch used the stock active DPI at `0x20003068`, which misses a held DPI-shift key ([porting checklist](../../docs/porting-checklist.md)).
- In `calibrate.html`, tick "Only at this DPI" and enter that stage's DPI as the base CPI.

### Stock onboard profiles

- The stock firmware keeps three, and the patch uses one curve for all three.
- In the factory configuration nothing on the mouse switches profiles: no button is mapped to it and no button combination does it (Inferred: Unicorn emulation of the stock image, 2026-11-13). Only vendor software can.
- A profile switch changes the DPI, so for a curve that applies only at one profile's DPI, tick "Only at this DPI" (`onlyAtBaseDpi`).

### LED chords turned off

The stock colour, speed and effect chords (Left + Middle + DPI, Middle + Back + DPI, Middle + Forward + DPI) write a 3-zone loop into a 1-zone profile and save it. On a retail mouse one press of Middle + Forward + DPI overwrote the stage count, the DPI stages, the stage colours and the left button's slot, so after a profile switch the mouse was very fast and left click did nothing until the settings page was restored (mouse-firmware-re, `firmware-subsystems.md` 2.6). The effects they cycle are never drawn by this firmware, so the patch sends these three chords to the end of the stock button handler (`0x142BE`, `0x143AC`, `0x143AE`): nothing is written or saved, and the third button's own action does not run, as in stock. Right + Middle + DPI (brightness) and the 5 s Left + Right + Middle factory reset are unchanged.

## Recovery

Verified on the cable (2026-11-13, `21ea252`):

- DDPI `ENTER_BOOTLOADER` with the magic `"BLRS"` (`0x424C5253`) gives the bootloader `258a:2103` after 1.0 s. Without it the patch answers `0xA4` (range error) and stays in the application.
- Holding LMB + RMB + DPI while the mouse powers up on the cable also gives `258a:2103` "Glorious bootloader". This confirms that the three pins the patch samples (P1.15, P1.13, P1.00) read low with the chord held. Which pin is which button (Left, Right, DPI) comes from the stock disassembly; this test does not tell them apart.
- To leave the bootloader without writing anything: `compx_usb_flasher.py dump --out <new file> --end 0x6020` (reads 32 bytes, then sends Exit). It returned the mouse to `258a:2018` three times.

The bootloader also has its own chord, which works whatever image is flashed (verified 2026-11-19): with the switch off and the cable unplugged, hold **Back + Forward + DPI** and plug the cable in. The mouse comes up as `258a:2103`. With the cable plugged in, the switch does not restart the mouse.

### Debug build: reading memory

`build_and_verify_patch.py --debug-peek` builds `CM2856_Mouse_USB_v1.00.00_OpenDDPIv1_peek.hex` with one extra command, opcode `0x7E` (`stock_ddpi_patch.c`, `DDPI_DEBUG_PEEK`, Unicorn test 12). It reads flash, FICR, UICR and RAM, and the NVMC / ACL registers, and nothing else; `peek_dump.py` drives it. It exists to read what the bootloader will not give out (the bootloader itself, the pages above `0x4D800`); that is how the bootloader was read on 2026-11-19. Any host program could read the unit's radio ID with it, so it is never released: flash the normal build back afterwards, and keep its dumps out of every repository.

## Verified on hardware

### Retail mouse

Verified on a retail mouse (2026-11-13), flashed with the read-back-verified flasher from mouse-firmware-re:

- It boots, the version reply carries `DP01`, and `GET_CAPABILITIES` / `GET_PROFILE` answer.
- With a RAM-only profile (up at 0.50x, window 0), up-and-down hand motion went from an up/down count ratio of 0.913 to 0.618 on the cable.
- Through the 2.4 GHz receiver the curve applies the same way: 0.938 flat vs 0.570 with up at 0.50x.
- `SIMULATE_DELTA` with the sensor idle matched the C engine bit for bit.
- `SAVE_FLASH` writes the profile to `0x7E000`: it survived a reboot and two full USB flashes (stock image restored, then the patch flashed again).
- Rolling back with the official `.hex` was verified the same way.
- Polling with the patch: 1000 Hz on the cable, about 963 Hz through the receiver while moving. Browser polling testers (OpenMouse showed 565 Hz) count coalesced `pointermove` events, not USB reports.

### Hardware-verified build

- Commit `21ea252` (branch `fix/audit-followups`, after PR #7 was merged): decoded image SHA-256 `34d827d537816fff3e5595bbe4c7b736e6af428a724f4732307385911f422c34`, 96,992 B, `0x6000..0x1DADF`, flashed and read back with the mouse-firmware-re flasher (2026-11-13).
- It adds the unchanged-save compare, the idle reset and the clock in `GET_CAPABILITIES` to `505404c`, the first build with the 2.4 GHz relay (SHA-256 `0ed3cb4b74d0ab5192f3708c40b25be52912c91876b973d0d8d3b821c17b794a`, 96,864 B, `0x6000..0x1DA5F`; a rebuild with Zephyr SDK 0.16.9 (gcc 12.2.0) gave the same code).
- Verified on `21ea252` through the receiver (2026-11-13): the curve applies (up/down ratio 0.681 with up at 0.50x, against 0.938 flat in the earlier test), and a second identical `SAVE_FLASH` answers in 24 ms instead of 402 ms (no page erase, no `0xA4`).
- The LED-chord fix (branch `fix/led-chords`, 2026-11-19, image SHA-256 `29e01a5663c98fb41ffd72b95b2aa1b7ac26f1ce2444be073d1ebdbea4b6e5b7`, 96,928 B) was flashed on the cable: after one press of each of the three chords and a profile switch, every button slot, the effect and the stage colours of profile 1 read back unchanged, and all buttons worked. Earlier builds after `21ea252` (DPI-shift tracking, the debug PEEK build) also ran on this mouse on 2026-11-19.

## Compilers

- The hardware-verified image `34d827d5...` was built with gcc 12.2.0 (Zephyr SDK 0.16.9).
- The same patch code at main `56afbb4` (only comments changed since `21ea252`) built with arm-none-eabi-gcc 13.2.1 (`13.2.rel1-2`, 20231009) gives SHA-256 `066e55e88bdeb697cd677e9b28fb257d7567bc98baedc14115ae28ef1899e67a`, 96,896 B.
- Both pass the 10 Unicorn tests of their commit, but only the gcc 12.2.0 image has run on a mouse.

## Not yet tested on hardware

- `calibrate.html` with the mouse in a real browser (**Send to mouse**, **Save on mouse**, **Turn curve off for calibration**).
- The link wait, `0xA4` retry, and downlink seq-62 wrap-overwrite retry through the receiver.
- `sensor_dpi` with a held DPI-shift key on a post-`56afbb4` patch build (Unicorn test 11 only; stock DPI shift itself is Verified, 2026-11-26).
- The ZMK board for this mouse in mouse-firmware-re (`devices/glorious-series-one-pro/zmk-board/`, never flashed; now has a CI-verified PAW3370 driver that `adapters/zephyr` can wrap), whose boot chord is separate code from the patch's.
- Anything on Windows or macOS.
