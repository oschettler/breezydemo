[![GitHub Discussions](https://img.shields.io/github/discussions/valdanylchuk/breezydemo)](https://github.com/valdanylchuk/breezydemo/discussions)

# BreezyBox shell demo for ESP32-S3

This is a demo for how you can turn an ESP32-S3 microcontroller into a **tiny instant-on PC** with its own shell, editor, compiler, and online apps installer. Something like Raspberry Pi, minus the overhead of a full server/desktop grade OS. I think ESP32 is underrated in hobby maker community for this PC-like use case. This demo uses [BreezyBox](https://github.com/valdanylchuk/breezybox), my mini-shell ESP-IDF component.

## That sounds too good to be true. What is BreezyBox anyway?

First of all, seeing is believing (click to watch the video):

[![Watch the video](https://img.youtube.com/vi/wlDsaQgWCaI/maxresdefault.jpg)](https://youtu.be/wlDsaQgWCaI)

Update: BreezyBox does not limit you to text. Here is another demo, showing a graphics test and a playthrough of my [esp32 Celeste/Scrolleste port](https://github.com/valdanylchuk/ccleste):

[![Watch the video](https://img.youtube.com/vi/nufOQWBmwpk/hqdefault.jpg)](https://youtu.be/nufOQWBmwpk)

It started as a "cyberdeck" style crafting project. Then I got carried away with the software part. I chose ESP32-S3 for the base platform. It has the nostalgic appeal of the DOS era PCs, with similar resources, and elbow-deep-in-bytes coding experience, plus modern wireless comms.

> ESP32-S3 can do everything those PCs did and more, but that is inconvenient out of the box, because that is not the commercial use case it is positioned for. It also forces away the code bloat. If you are like me, and love small elegant things, and technology that punches way above its weight, you ought to try it!

So anyway, I decided to try and package some key missing parts: a basic vterm, the current working directory (CWD) tracking, a few familiar UNIX-like commands, and an app installer. Believe it or not, the rest is already there in ESP-IDF components, including the elf_loader with dynamic linking.

The result is called "BreezyBox", by analogy with the BusyBox commands suite. The name is just a light joke, it is not meant to be a full clone. You can import it with one command in your ESP-IDF project, and if you have some stdio going, even at "Hello World" level, it should mostly just work. I call it a "mini shell", a naïve user might call it an OS (it is not, it runs on FreeRTOS), and you can also call it the userland layer.

## Supported Boards

This demo currently supports the following Sunton ESP32-S3 display boards:

| Board | Display | Resolution | Build Command |
|-------|---------|------------|---------------|
| **ESP32-8048S070C** | 7-inch | 800x480 | `idf.py build` (default) |
| **ESP32-8048S043C** | 4.3-inch | 800x480 | `idf.py -D BOARD_ESP32_8048S043C=1 build` |

Both boards support:
- BLE keyboard input (US layout)
- USB serial console
- PWM backlight control

## How to Build

### Prerequisites

1. Install [ESP-IDF v5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/get-started/):
   ```bash
   mkdir -p ~/esp && cd ~/esp
   git clone -b v5.5 --recursive https://github.com/espressif/esp-idf.git
   cd esp-idf && ./install.sh esp32s3
   ```

2. Source the ESP-IDF environment:
   ```bash
   . ~/esp/esp-idf/export.sh
   ```

### Build for ESP32-8048S070C (7-inch, default)

```bash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

### Build for ESP32-8048S043C (4.3-inch)

```bash
idf.py -D BOARD_ESP32_8048S043C=1 build
idf.py -p /dev/ttyUSB0 flash monitor
```

Or uncomment `set(BOARD_ESP32_8048S043C 1)` in `main/CMakeLists.txt`.

## Bluetooth Keyboard

To connect a BLE keyboard:
1. Put your keyboard in pairing mode
2. Run `btscan` in the shell
3. The keyboard will auto-connect on subsequent boots

Available commands: `btscan`, `btconnect`, `btstatus`, `btclear`

## This repo is just one possible example

The BreezyBox component leaves the display and other board configuration details to the user's firmware project, providing mainly the vterm/vfs features, and some shell commands. You can see how all the parts connect, and adapt it to your display/board, or just copy some code snippets from here.

## How to Adapt to Other Boards

I suggest just fork it, clone it, and try to make it work on your board. Mine was about 40€; you can start with some random $10 two inch LCD S3 dev board if you like. Hint: LVGL text label control is the easiest path to stdout on LCD that works almost everywhere. You can also start with a headless board over USB console, that takes zero code, and gives you free ANSI codes in standard IDF Monitor in VSCode (or in Tabby).

You do not have to write your own font renderer like I did here; that was just to push past 30 FPS on a display slightly too large for this chip.

## License

This is free software under [MIT License](LICENSE).

## Contributing: Help Wanted!

The best help is currently more testing beyond "works on my computer", more shared examples and fun use cases:

1. More ELF apps – see the examples at my [breezyapps repo](https://github.com/valdanylchuk/breezyapps), they are super easy to follow. Even a carefully written stdlib C program with no platform-specific bits may work sometimes, also with some ANSI codes. But be sure to verify on the actual ESP32-S3: the memory is tight, the larger PSRAM requires alignment, and there are other limits and quirks. You can publish and install the apps using your own repo.

2. More full example firmware repositories: for different boards, with different styles. Maybe you provide the basic LVGL text label example on some popular board. Maybe you prefer C++ to plain C. Maybe you embrace the GUI. Maybe you port some retro games. Maybe you even make it work on P4, or C6 (RISC-V, a completely different CPU). Maybe you attach some cool gadgets to it. Maybe you build an extra cool cyberdeck case. Or maybe you reproduce the exact same thing, and just share your setup experience and hands-on impressions.

It would be so cool to see more people using BreezyBox, and to have more ready-to-clone examples for everyone!

## Community repos

Always exciting to see other people try BusyBox! Let me know if you have a repo I can link here.

- [grahamg/esp32s3-N16R8-breezybox](https://github.com/grahamg/esp32s3-N16R8-breezybox) The same chip, different board; aiming for ssh use case; more detailed Readme.

- [oschettler/breezydemo](https://github.com/oschettler/breezydemo) The same chip, different board; ESP32-8048S043C; 4.3-inch; 800x480.

## Discussions: Drop by and say hello!

Please take a moment and [introduce yourself in our GitHub Discussions!](https://github.com/valdanylchuk/breezydemo/discussions/new?category=general) Use "watch project" button on the upper right to follow those.

Have fun!