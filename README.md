# MSX emulator for the ESP32-S3

An MSX1, MSX2 and MSX2+ emulator for the **ESP32-S3 N16R8**, with a **3.5" SPI LCD with touch**,
a **USB keyboard** on the host port and a **microSD card**. The hardware and the LCD, touch,
keyboard and SD modules are the same as in the `ESP32-S3_Writerdeck_LCD` project. The emulator
follows the architecture of [openMSX](https://github.com/openmsx/openmsx), simplified to fit
and run in real time on the microcontroller.

The user interface is in **English** or **Portuguese**: switch it in the menu (**Language**).

![LCD adaptation](docs/lcd_adaptation.png)

*Screens made by the emulator's own code (PC test, `tools/host_test`): the C-BIOS logo in
SCREEN 5 scaled 1.5x, SCREEN 0 with 80 columns, SCREEN 7 (512x212) and the 1:1 "sharp" mode.*

## Hardware

| Part | Connection |
|---|---|
| ESP32-S3 N16R8 | 16 MB QIO flash, 8 MB octal PSRAM |
| 3.5" Waveshare RPi LCD (A), ILI9486 480x320 | MISO 13, MOSI 11, SCLK 12, CS 10, DC 9, RST 8 |
| XPT2046 touch | same SPI, CS 14 |
| microSD reader | same SPI, CS 6 (4 MHz) |
| USB keyboard | native USB port (GPIO 19/20) in host mode |
| Sound (optional) | I2S to a MAX98357A/PCM5102 (pins in `src/config.h`, off by default) |
| Debug serial | UART0 (the "COM" port), 115200 |

### Wiring

![Wiring: ESP32-S3, LCD + touch, microSD, I2S amplifier, USB keyboard](docs/wiring.svg)

The LCD, the touch controller and the microSD reader share **one SPI bus** (SCLK, MOSI and
MISO); each has its own chip select. The firmware never lets two of them talk at the same time
(`LcdLock` in `src/lcd.h`).

| ESP32-S3 | Signal | LCD (A) 26-pin header | microSD module | MAX98357A (optional) |
|---|---|---|---|---|
| GPIO 12 | SPI clock | pin 23 (LCD_SCK / TP_SCK) | SCK | |
| GPIO 11 | SPI MOSI | pin 19 (LCD_SI / TP_SI) | MOSI | |
| GPIO 13 | SPI MISO | pin 21 (TP_SO) | MISO | |
| GPIO 10 | LCD chip select | pin 24 (LCD_CS) | | |
| GPIO 9 | LCD data/command | pin 18 (LCD_RS) | | |
| GPIO 8 | LCD reset | pin 22 (RST) | | |
| GPIO 14 | Touch chip select | pin 26 (TP_CS) | | |
| GPIO 6 | SD chip select | | CS | |
| GPIO 4 | I2S bit clock | | | BCLK |
| GPIO 5 | I2S word select | | | LRC |
| GPIO 7 | I2S data | | | DIN |
| 5V | power | pins 2, 4 | VCC (5V modules) | VIN |
| 3V3 | power | pins 1, 17 | VCC (3.3V modules) | |
| GND | ground | pins 6, 9 | GND | GND |
| GPIO 19 / 20 | USB D- / D+ | USB-OTG port: keyboard or hub (the port must get 5V on VBUS) | | |
| GPIO 43 / 44 | UART0 TX / RX | UART port: flashing and the serial log | | |

- The touch interrupt (TP_IRQ, header pin 11) is not used: the touch is read by polling.
- The I2S pins are the suggested ones. The sound output is off until they are set in
  `src/config.h` (`PIN_I2S_BCLK`, `PIN_I2S_LRCK`, `PIN_I2S_DOUT`).
- Do not use GPIO 0, 3, 45 and 46 (strapping), 19 and 20 (USB), 26–32 (flash), 33–37 (octal
  PSRAM) or 43 and 44 (UART0).

## What is emulated

The modules are in `src/msx/`. The equivalent openMSX names are in parentheses.

| Part | File | Notes |
|---|---|---|
| Z80 CPU (`CPUCore`) | `Z80.cpp` | All instructions, including the undocumented ones (IXh/IXl, SLL, DDCB with copy, X/Y flags). Counts cycles with the MSX M1 wait state. |
| VDP (`VDP`, `SpriteChecker`) | `VDP.cpp` | TMS9918 (MSX1), V9938 (MSX2) and V9958 (MSX2+, YJK of SCREEN 10/11/12). All modes, TEXT2 with blink, sprite modes 1 and 2 (CC/IC, collision, 5th/9th sprite), line interrupt, palette. |
| VDP commands (`VDPCmdEngine`) | `VDPCmd.cpp` | HMMC, YMMM, HMMM, HMMV, LMMC, LMCM, LMMM, LMMV, LINE, SRCH, PSET, POINT with the logical operations. Commands finish at once, without the real VDP timing. |
| Slots (`MSXCPUInterface`) | `MSXMotherBoard.cpp` | Primary and expanded slots, page switching in 8 KB blocks through direct pointers. |
| RAM (`MSXMemoryMapper`) | `Devices.cpp` | 256 KB with memory mapper (64 KB on the MSX1), in PSRAM. |
| Cartridges (`RomFactory`) | `Devices.cpp` | Plain, Konami, Konami SCC, ASCII 8K, ASCII 16K, generic 8K and MSX-DOS2 (`RomMSXDOS2`). The type is detected with the same heuristic as openMSX; MSX-DOS2 by the file name ("DOS2" or `[MSXDOS2]`). |
| SCC (`SCC`) | `Sound.cpp` | 5 wave channels. |
| PSG (`AY8910`) | `Sound.cpp` | 3 channels, noise and envelope. It also reads the joystick. |
| PPI / keyboard (`MSXPPI`) | `MSXMotherBoard.cpp` | 11x8 matrix, CAPS LED and key click. |
| RTC (`RP5C01`) | `MSXMotherBoard.cpp` | Clock registers and the CMOS RAM, saved on the card for each machine (`/openmsx/cmos`). The clock does not advance. |
| Disk (`WD2793`, `PhilipsFDC`, `NationalFDC`, `MicrosolFDC`) | `Devices.cpp` | 360/720 KB `.DSK` images on the SD card, drives A: and B:. Read, write and format. |
| Panasonic disk (`TC8566AF`, `TurboRFDC`) | `Devices.cpp` | The uPD765 compatible controller of the FS-A1WX/WSX (and turboR), with the ROM in 16 KB banks. Same `.DSK` images, read by sector (no raw track or timing emulation). |
| Sunrise IDE interface (`SunriseIDE`, `IDEHD`) | `Devices.cpp` | Flash ROM of up to 512 KB in 16 KB banks, IDE registers at 7C00–7EFF and an ATA hard disk (IDENTIFY, LBA sector read/write, software reset) in an image on the card. Without an image, it answers like a missing drive. |

### Machines

Each machine is a text file in **`/openmsx/machines`** on the card, like the openMSX machine
XML files, only much simpler. The file gives the name, the model (which picks the VDP) and the
slot of each ROM, the RAM and the disk interface. The **Machine** menu reads the folder again
every time it opens, so you can create or edit machines without rebuilding or restarting.

```
# MSX2 with C-BIOS
name       = MSX2 (C-BIOS)
model      = MSX2                                   # MSX1, MSX2 or MSX2+
rom        = 0   0000 cbios/cbios_main_msx2.rom     # slot, address (hex), file
rom        = 0   8000 cbios/cbios_logo_msx2.rom  optional
rom        = 3-0 0000 cbios/cbios_sub.rom
disk       = 3-1 cbios/cbios_disk.rom national      # national, philips, tc8566af or microsol
ram        = 3-2 256                                # slot, KB (memory mapper)
cartridge1 = 1
cartridge2 = 2                                      # "none": no such cartridge
```

- **Slot:** `p` (primary, 0 to 3) or `p-s` (secondary). Using `p-s` makes slot `p` expanded.
- **Files:** relative to `/openmsx/bios`, or full paths starting with `/`.
- **`optional`** at the end of the line: the machine starts even without that file.
- **Rules:** one RAM and one disk interface per machine; several ROMs can share the same slot
  at different addresses. A file with an error shows in the menu as "ERROR in the file", and
  choosing it shows the line and the reason.

The firmware writes these machines to the folder, only the missing ones (an edited file is
never replaced; to get the original back, delete it and restart). Without a card, it uses the
same machines, built into the program:

| File | Machine | ROMs in `/openmsx/bios` | FDC |
|---|---|---|---|
| `01_msx2p_cbios.txt` | MSX2+ (C-BIOS) | `cbios/cbios_main_msx2+.rom`, `cbios/cbios_logo_msx2+.rom`, `cbios/cbios_sub.rom`, `cbios/cbios_disk.rom` | National |
| `02_msx2_cbios.txt` | MSX2 (C-BIOS) | `cbios/cbios_main_msx2.rom`, `cbios/cbios_logo_msx2.rom`, `cbios/cbios_sub.rom`, `cbios/cbios_disk.rom` | National |
| `03_msx1_cbios.txt` | MSX1 (C-BIOS) | `cbios/cbios_main_msx1.rom`, `cbios/cbios_logo_msx1.rom`, `cbios/cbios_disk.rom` | National |
| `11_msx2p_original.txt` | MSX2+ (original BIOS) | `msx2p.rom`, `msx2pext.rom`, `disk.rom` (optional) | Philips |
| `12_msx2_original.txt` | MSX2 (original BIOS) | `msx2.rom`, `msx2ext.rom`, `disk.rom` (optional) | Philips |
| `13_msx1_original.txt` | MSX1 (original BIOS) | `msx.rom`, `disk.rom` (optional) | Philips |

`sd_example/openmsx/machines/14_msx2p_brazilian.txt` is the blueMSX "MSX2+ - Brazilian"
machine converted (copy it to the card's machines folder and its ROMs to
`/openmsx/bios/msx2p_br`). The file lists what differs from blueMSX.

The machine in use is saved in `/openmsx/emulator.cfg` by its file name and starts again at
the next power-on. If that machine is gone or does not start (a missing BIOS file, an error in
its file), the emulator starts the MSX2 with C-BIOS (`02_msx2_cbios.txt`), and then the first
machine that works.

On MSX2 and MSX2+ machines, the RTC memory (the "battery-backed CMOS" where the BIOS keeps
`SET SCREEN`, `SET BEEP`, `SET TITLE`, `SET PROMPT`, the screen adjust...) is saved in
`/openmsx/cmos/<machine>.cmos`, one file per machine. It is written 1 s after the MSX stops
changing it, and also before switching machines or opening the menu. Delete the file to go
back to the BIOS defaults.

**C-BIOS** is a free BIOS (BSD-style license, see `sd_example/openmsx/bios/cbios/README_cbios_license.txt`).
It is built into the firmware, which writes it to the card by itself (see "SD card" below). It
runs cartridges and boots MSX-DOS 1 from disk, but **has no MSX-BASIC**.

For BASIC, use the BIOS of a real MSX (the ROM of your own machine; it does not come with the
project). For the MSX2:

- `msx2.rom` (32 KB): BIOS + BASIC
- `msx2ext.rom` (16 KB): SUB-ROM

The disk interface type must match the ROM:

- `philips`: WD2793 with registers at 0x7FF8, as in the Philips VG-8235 and NMS-8245 and the
  Sony HB-F700 (the default);
- `national`: WD2793 with registers at 0x7F80 (`cbios_disk.rom` uses this one);
- `tc8566af`: the Panasonic controller (FS-A1WX, FS-A1WSX and turboR), with registers at
  0x7FF8–0x7FFB (and the turboR's 0x7FF2–0x7FF5) and the ROM bank switch at 0x7FF0;
- `microsol`: the Brazilian Microsol/DDX interface (`MICROSOLDISK.ROM`), a WD2793 on I/O ports
  0xD0–0xD4, with the 16 KB ROM mirrored in all four pages. Its DOS kernel switches slots with
  its own routines, so keep the BIOS in a slot that is not expanded (`rom = 0 0000 ...`).

### Sunrise IDE interface (hard disk)

Add an `ide` line to the machine file, with the slot and the interface ROM (Nextor for the
Sunrise IDE, or the original Sunrise firmware), up to 512 KB:

```
ide        = 3-3 sunrise/nextor.rom      # ROM in /openmsx/bios/sunrise
```

- Use a free slot. An empty subslot of slot 3 (such as `3-3`) is the simplest.
- To put it in a cartridge slot, as with the real interface, also write
  `cartridge2 = none` (or `cartridge1`). The emulator does not allow a cartridge and a part in
  the same slot.
- The hard disk image is in `/openmsx/hds`, chosen in the menu under **Hard disk (IDE)**. It is
  a raw file, like the openMSX hard disk images (`.dsk`, `.hdd`, `.img`...).
- The menu can also create a new 32 or 128 MB image, already partitioned and formatted (one
  empty FAT16 partition, `src/hd_image.cpp`): Nextor shows it as a drive right away. To change
  the partitions, use Nextor's FDISK (`CALL FDISK` in BASIC) and restart. An image of zeros
  (made on the PC, for example) has no partition: Nextor loads, but shows no drive until it is
  partitioned with FDISK.
- With the original Sunrise firmware (not Nextor), partition the disk with its own tools.
- Changing or disconnecting the hard disk restarts the MSX.

## Fitting the resolution to the 480x320 LCD

The MSX2 draws up to 512x212, and the LCD is 480x320 (`src/Display.cpp`):

| MSX mode | "Scaled" screen (default) | "Sharp" screen |
|---|---|---|
| 256 pixel lines (SCREEN 1-5, 8, 10-12 and MSX1) | 1.5x: 384x318 (212 lines) or 384x288 (192 lines), centered | 1:1, centered |
| SCREEN 6 and 7 (512 pixels) | 512 to 480: every 16 pixels become 15, and the two middle ones are blended (nothing disappears) | same (512 pixels do not fit 1:1) |
| SCREEN 0 with 80 columns (TEXT2) | the text fills exactly 480 pixels, shrunk to leave a margin (below) | same |
| Vertical | 1.5x: every 2 lines become 3 (212 to 318) | 1:1 |

In 80 column mode the text would touch both edges of the panel, which usually hides a few
pixels on each side. So it is shrunk to fit with a margin: 12 pixels on each side by default
(480 to 456, blending the neighbors where a pixel falls between two). The margin is the
`margin80` line of `/openmsx/emulator.cfg`, from 0 (1:1, no margin) to 60.

To fit in the 20 MHz SPI:

- Only the lines that changed since the last frame go to the LCD, grouped in rectangles.
- The emulation always runs at 60 frames per second (50 in PAL mode).
- When the LCD cannot keep up, the screen skips frames. Sprite collisions are still computed.
- Every 5 s the serial log shows how many frames were emulated and how many went to the LCD.

If your LCD accepts it, raise `SPI_FREQUENCY` in `platformio.ini` (27 MHz usually works on
the RPi LCD (A)). Test before relying on it.

## Keyboard

The mapping is by position, in the international MSX layout (`src/msx_keyboard.cpp`):

| USB keyboard | MSX |
|---|---|
| Letters, numbers, symbols | same position |
| Shift / Ctrl / Caps Lock | SHIFT / CTRL / CAPS |
| Left Alt / AltGr | GRAPH / CODE |
| F1 to F5 | F1 to F5 |
| F6 or Page Up | SELECT |
| F7, End or Pause | STOP |
| Home / Insert / Delete / Backspace | HOME / INS / DEL / BS |
| Arrows and numeric keypad | arrows and numeric keypad |
| **F12** | **emulator menu** |

With "Arrows as joystick" on, the arrows become joystick 1. Space becomes button A and M
becomes button B; both keys still work as keys too.

## Menu

Open the menu with **F12** or by touching the screen. Use the arrows, Enter and Esc, or touch
the item. The number keys 1 to 8 pick the visible row.

- Cartridge 1 and 2: choose a ROM in `/openmsx/roms` (the MSX restarts) or eject
- Disk A: and B: choose a `.DSK` in `/openmsx/disks` (swapped with the MSX running) or eject
- Hard disk (IDE): choose an image in `/openmsx/hds`, create a formatted one or disconnect it
  (the MSX restarts). Only on machines with an `ide` line.
- Machine: MSX1, MSX2 or MSX2+, with C-BIOS or an original BIOS
- Screen: scaled 1.5x or sharp 1:1
- Arrows as joystick
- Restart the MSX
- Calibrate the touch screen. Touching the screen at power-on also recalibrates.
- **Language: English / Idioma: Portugues** switches the interface language

The choices are saved in `/openmsx/emulator.cfg` on the card and come back at power-on. The
LCD font has no accents, so the Portuguese texts are written without them. The serial debug
log is always in English.

If the automatic detection gets a cartridge's mapper wrong, put the type in the file name:
`[KONAMI]`, `[SCC]`, `[ASCII8]`, `[ASCII16]`, `[PLAIN]` or `[GENERIC8]`.
Example: `Game [ASCII16].rom`.

## SD card

Everything the emulator uses is on the SD card (FAT16, FAT32 or exFAT), in the **`/openmsx`**
folder. The ESP32-S3 internal flash holds only the program: `partitions.csv` has no file
partition, and the settings and touch calibration are not kept in NVS.

There is no need to prepare the card. At power-on, the firmware (`src/storage.cpp`):

1. creates `/openmsx` and the missing subfolders;
2. writes C-BIOS to `/openmsx/bios/cbios`, only the missing files (it is built into the
   program, generated by `tools/make_cbios_embedded.py`);
3. writes `/openmsx/roms/keyboard_test.rom`, if missing: a test cartridge made for this
   project (generated by `tools/make_keyboard_test_rom.py`) that shows on the screen what is
   typed. Useful because C-BIOS has no BASIC: without a cartridge it stops at "No cartridge found.";
4. writes a `README.txt` explaining the folders, if there is none.

**Files already on the card are kept:**

- the card is never formatted;
- nothing outside `/openmsx` is created, changed or deleted;
- inside `/openmsx`, a file that already exists is not replaced.

The only things the MSX writes by itself are the `.DSK` images you put in a drive and the
hard disk image, when a program saves to disk.

```
/openmsx/bios/cbios/      C-BIOS (written by the firmware)
/openmsx/bios/            original BIOS ROMs: msx2.rom, msx2ext.rom, disk.rom... (optional)
/openmsx/roms/            .rom/.mx1/.mx2 cartridges (subfolders allowed)
/openmsx/disks/           .dsk images
/openmsx/hds/             hard disk images for the IDE interface
/openmsx/cmos/            RTC memory (BIOS settings) of each MSX2/2+ machine
/openmsx/machines/        machine descriptions (.txt)
/openmsx/emulator.cfg     settings (delete it to go back to the defaults)
/openmsx/touch.cal        touch calibration (delete it to calibrate again)
/openmsx/README.txt
```

The project's `sd_example/openmsx` folder has the same layout, if you prefer to copy it from
the PC.

### Cards from older versions (Portuguese names)

Older versions of this firmware used Portuguese names on the card. They keep working, and
nothing is renamed or deleted:

- if `/openmsx/maquinas` exists and `/openmsx/machines` does not, the machines are read from
  (and the defaults written to) `/openmsx/maquinas`; the same for `/openmsx/discos` and
  `/openmsx/disks`;
- machine files with the old keys (`nome`, `modelo`, `disco`, `cartucho1`, `cartucho2`,
  `opcional`, `nenhum`) are still accepted;
- if there is no `emulator.cfg`, the settings are read from `emulador.cfg` (old keys and
  values converted) and saved from then on to `emulator.cfg`; `toque.cal` is read if there is
  no `touch.cal`.

## Build and flash

PlatformIO, with the same platform as the Writerdeck:

```bash
pio run -t upload
```

```bash
pio device monitor
```

Serial goes out through UART0, since the native USB port is used by the keyboard.

## PC tests

`tools/host_test` builds the emulator core and `Display.cpp` on Linux, without the board. The
stubs are in `tools/host_test/stubs`. The test boots C-BIOS and saves the final screen as PPM.
That is how the images above were made.

`test_host` builds the machine from a file in `sd_example/openmsx/machines`, as the firmware
does (`SD_ROOT` changes the folder that plays the card):

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -DHOST_TEST -Istubs -I../../src -o test_host test_host.cpp host_stubs.cpp ../../src/machines.cpp ../../src/storage.cpp ../../src/lang.cpp ../../src/msx/*.cpp
```

```bash
cd tools/host_test && ./test_host 02_msx2_cbios.txt 600 screen.ppm ../../sd_example/openmsx/roms/keyboard_test.rom - "hello"
```

`test_display` takes a frame saved by `test_host` and makes the two LCD images (scaled and
sharp):

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -DHOST_TEST -Istubs -I../../src -o test_display test_display.cpp host_stubs.cpp ../../src/Display.cpp && ./test_display screen.ppm 0 screen
```

`test_storage` prepares a simulated card in a folder and checks that the files already there
are kept:

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -DHOST_TEST -Istubs -I../../src -o test_storage test_storage.cpp host_stubs.cpp ../../src/storage.cpp ../../src/machines.cpp ../../src/lang.cpp
```

`test_tc8566af` talks to the Panasonic controller through the disk ROM addresses (SPECIFY,
RECALIBRATE, SEEK, READ/WRITE DATA, Terminal Count, READ ID, FORMAT and bank switching) on a
`.DSK` image with known contents:

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -DHOST_TEST -Istubs -I../../src -o test_tc8566af test_tc8566af.cpp host_stubs.cpp ../../src/msx/*.cpp && ./test_tc8566af
```

`test_ide` builds a board with the Sunrise IDE interface in slot 1 and checks the ROM bank
switch, IDENTIFY, reading and writing sectors on a 2 MB image, the errors (outside the disk
and unknown command), the missing slave and the software reset:

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -DHOST_TEST -Istubs -I../../src -o test_ide test_ide.cpp host_stubs.cpp ../../src/msx/*.cpp && ./test_ide
```

`test_hd_image` writes a new hard disk image the way the menu does (MBR and an empty FAT16
partition). Check it with `fsck.fat -n` on the partition, or boot Nextor on it with `test_host`
(the `HD` variable inserts a hard disk image, relative to `SD_ROOT`):

```bash
cd tools/host_test && g++ -O2 -std=gnu++17 -o test_hd_image test_hd_image.cpp ../../src/hd_image.cpp && ./test_hd_image hd.dsk 32
```

```bash
cd tools/host_test && HD=/openmsx/hds/hd.dsk ./test_host my_ide_machine.txt 2400 screen.ppm - - "files
"
```

## Known limitations

- VDP commands finish at once, without the real timing. Games that depend on how long the
  commands take may run faster.
- Not emulated yet: V9958 horizontal scroll (R26/R27), interlace, MSX-MUSIC (FM-PAC),
  MSX-AUDIO, Kanji, cassette, mouse and cartridge SRAM (ASCII with save).
- The RTC memory is kept (and saved on the card), but the clock does not advance.

## License

GPL-2.0, the same as openMSX, on which the architecture is based (see `LICENSE`). The built-in
C-BIOS (also in `sd_example`) has its own BSD-style license. The
`lib/ESP32_USB_Host_HID` library is Apache-2.0.
