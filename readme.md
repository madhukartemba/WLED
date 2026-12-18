<p align="center">
  <img src="/images/wled_logo_akemi.png">
  <a href="https://github.com/wled-dev/WLED/releases"><img src="https://img.shields.io/github/release/wled-dev/WLED.svg?style=flat-square"></a>
  <a href="https://raw.githubusercontent.com/wled-dev/WLED/main/LICENSE"><img src="https://img.shields.io/github/license/wled-dev/wled?color=blue&style=flat-square"></a>
  <a href="https://wled.discourse.group"><img src="https://img.shields.io/discourse/topics?colorB=blue&label=forum&server=https%3A%2F%2Fwled.discourse.group%2F&style=flat-square"></a>
  <a href="https://discord.gg/QAh7wJHrRM"><img src="https://img.shields.io/discord/473448917040758787.svg?colorB=blue&label=discord&style=flat-square"></a>
  <a href="https://kno.wled.ge"><img src="https://img.shields.io/badge/quick_start-wiki-blue.svg?style=flat-square"></a>
  <a href="https://github.com/Aircoookie/WLED-App"><img src="https://img.shields.io/badge/app-wled-blue.svg?style=flat-square"></a>
  <a href="https://gitpod.io/#https://github.com/wled-dev/WLED"><img src="https://img.shields.io/badge/Gitpod-ready--to--code-blue?style=flat-square&logo=gitpod"></a>
</p>

# Welcome to WLED! ✨

A fast and feature-rich firmware for ESP32 microcontrollers to control addressable LEDs — from simple strips to large 2D matrices and HUB75 panels.

Originally created by [Aircoookie](https://github.com/Aircoookie), now maintained by a community of contributors.

> **This fork** (bedroom ambient light) is WLED 16.0.1 plus three usermods: **Presense**
> (RD-03E radar + APDS-9930 light sensor auto on/off with night mode), **TouchButtons** and
> **BurnInProtection**. See [Fork setup](#-fork-setup) below.

## 📦 Fork setup

**Hardware**

| | |
| --- | --- |
| LED data | GPIO 23, 827 × WS2812B (skip the first LED) |
| Power | 5 V 30 A supply, ABL limit 30000 mA |
| RD-03E radar | RX 18, TX 19 (configurable in Usermod settings) |
| APDS-9930 light sensor | I2C SDA 21, SCL 22 (or WLED's global I2C pins) |
| Touch buttons | power 27, dimmer 26, brighter 25, effect 33 (configurable) |
| Analog mic | GPIO 34 (AudioReactive) |

A fresh flash already defaults to the LED pin, LED count, current limit and mic pin above.

**Build and flash**

```sh
pio run -e esp32dev_ambient                 # build
pio run -e esp32dev_ambient -t upload       # flash over USB
# or upload .pio/build/esp32dev_ambient/firmware.bin from WLED's Update page (OTA)
```

**Presense night mode**

During the night window (or always, if set), only *large* movements switch the light on. Turning
over in bed is ignored, but getting up is not. A movement counts if the radar reports motion for
at least *motion time* within the last *motion window* (works whichever way you walk), or if you
move at least *min movement* away from where you were lying for *min duration*. The radar's
distance for someone lying still can jump around, so the second rule also needs reported motion. Night mode can
also lower the radar's own sensitivity to movement (*night radar sensitivity*, 50% = half as
sensitive), but this is off by default (0 = same as day): changing it means a config session with
the module at every day/night switch, and one of those froze the radar until the light was
power-cycled. Night mode can use its own timeout and brightness. Configure it under **Config → Usermods → Presense → night**; the schedule needs
**NTP enabled** and the right **time zone** (Config → Time & Macros). The info panel shows a live
"Motion" and "Movement" readouts to help tune *motion time* and *min movement*, and night mode can be switched from the
info panel or the JSON API: `{"Presense":{"nightMode":"ALWAYS"}}` (`OFF` / `SCHEDULE` / `ALWAYS`).
A night mode chosen there (or from Home Assistant) is saved.

When the night window ends while someone is still in the room, the night rules stay in effect
(*morning hold*, info panel: "active until you get up") until they actually get up, the room is
empty, or 6 hours pass, so someone still asleep doesn't switch the light on at 7:00. The radar can
lose a sleeping person for several minutes, so Occupancy is held for *occupancy timeout* (default
20 min) at night instead of the *radar timeout*. The light sensor only switches between dark and
bright after 3 readings in a row agree (5 readings a second, so it still reacts within ~0.5 s),
so one bad reading can't toggle the strip. When the room becomes bright (e.g. the main light is switched on),
the strip turns off even if it was switched on by hand; otherwise a manual on/off is kept until
the next presence or darkness change.

**Home Assistant (MQTT)**

With MQTT enabled (Config → Sync Interfaces), Presense announces itself through MQTT discovery as a
device called "*&lt;name&gt;* Sensors":

| Entity | Type | Meaning |
| --- | --- | --- |
| Occupancy | binary sensor | someone in the room (radar, *radar timeout*; *night → occupancy timeout* at night), also while asleep |
| Night motion | binary sensor | a large movement while night mode is active (e.g. getting up) |
| Night mode active | binary sensor | night mode currently in effect |
| Illuminance | sensor (lx) | ambient light from the APDS-9930 |
| Radar distance | sensor (m) | distance to the person, unknown when nobody is there |
| Night mode | select | Off / Scheduled / Always |

State goes to `<device topic>/presense/state` (JSON) and night mode can also be set by publishing
`Off`, `Scheduled` or `Always` to `<device topic>/presense/night_mode/set`. Turn
*homeAssistantDiscovery* off in the Presense settings to remove the entities.

## ⚙️ Features

### Effects & Visuals
- [**200+ built-in effects**](https://kno.wled.ge/features/effects/) including classic animations, audio-reactive, and 2D/matrix effects
- [50+ color palettes](https://kno.wled.ge/features/palettes/) plus a built-in **custom palette editor** (PixelForge)
- [**2D LED matrix support**](https://kno.wled.ge/advanced/mapping/) with dedicated 2D effects and flexible panel mapping
- [**HUB75 RGB matrix panel support**](https://kno.wled.ge/advanced/HUB75/) (ESP32)
- [**AudioReactive**](https://kno.wled.ge/advanced/audio-reactive/) effects — included by default, responding to sound via microphone, line-in, or network audio source
- Effect blending for smooth transitions between animations
- Antialiased drawing functions for smooth graphics

### Segments & Control
- [**Segments**](https://kno.wled.ge/features/segments/) — apply different effects, colors and palettes to independent parts of your LED setup simultaneously
- Up to **250 presets** to save and recall colors, effects and segment configurations — supports [playlists](https://kno.wled.ge/features/presets/) for automated cycling
- Nightlight function with configurable dimming curve
- Configurable **Auto Brightness Limiter** (per output) for safe operation

### Hardware Support
- **ESP32** (all variants: original, S2, S3, C3)
- [**Up to 17 LED outputs**](https://kno.wled.ge/features/multi-strip/) on ESP32 using parallel I2S + RMT
- [Addressable LED support](https://kno.wled.ge/basics/compatible-led-strips/): WS2812B, WS2811, WS2815, SK6812, WS2805, TM1914, APA102, WS2801, LPD8806, and many more
- RGBW, [RGB+CCT](https://kno.wled.ge/features/cct/) and white-only strips
- PWM outputs for analog LEDs and dimmers
- [**Ethernet** support](https://kno.wled.ge/features/ethernet-lan/) for a wide range of boards (QuinLED, LILYGO, Olimex, and more)
- Filesystem-based config for easy backup and restore of presets and settings
- Full OTA firmware updates (HTTP + ArduinoOTA), password-protectable

### Connectivity & Integrations
- **WLED app** for [Android](https://play.google.com/store/apps/details?id=ca.cgagnier.wlednativeandroid) and [iOS](https://apps.apple.com/gb/app/wled-native/id6446207239)
- [JSON](https://kno.wled.ge/interfaces/json-api/) and [HTTP request](https://kno.wled.ge/interfaces/http-api/) APIs
- **Multi-WiFi** — connect to up to 3 networks with automatic AP fallback
- **ESP-NOW** wireless sync between devices (no WiFi router required)
- [**MQTT**](https://kno.wled.ge/interfaces/mqtt/) with Home Assistant discovery
- [**E1.31, Art-Net**](https://kno.wled.ge/interfaces/e1.31-dmx/), [DDP](https://kno.wled.ge/interfaces/ddp/) and [TPM2.net](https://kno.wled.ge/interfaces/udp-realtime/) for DMX/professional lighting control
- [UDP realtime sync](https://kno.wled.ge/interfaces/udp-notifier/) across multiple WLED devices
- Alexa voice control (on/off, brightness, color)
- [Philips Hue sync](https://kno.wled.ge/interfaces/philips-hue/)
- [diyHue](https://github.com/diyhue/diyHue) and [Hyperion](https://github.com/hyperion-project/hyperion.ng) integration
- [Adalight / TPM2](https://kno.wled.ge/interfaces/serial/) (PC ambilight via serial)
- [Infrared remote control](https://kno.wled.ge/interfaces/infrared/) (24-key RGB, receiver required)
- Timers and schedules (NTP time sync, full timezone and DST support)

### Developer-Friendly
- **Usermod system** — extend WLED with community or custom modules without modifying core code
- Large and active [usermod library](https://kno.wled.ge/advanced/community-usermods/) including AudioReactive, temperature sensors, rotary encoders, displays, and much more
- Well-documented [JSON API](https://kno.wled.ge/interfaces/json-api/)
- Licensed under the **EUPL v1.2**

## 📲 Quick start guide and documentation

See the [documentation at kno.wled.ge](https://kno.wled.ge)!

[Tutorials and getting-started guides](https://kno.wled.ge/basics/tutorials/) to help you get your project running quickly.

## 🖼️ User interface

<img src="/images/macbook-pro-space-gray-on-the-wooden-table.jpg" width="50%"><img src="/images/walking-with-iphone-x.jpg" width="50%">

## 💾 Compatible hardware

See the [compatible hardware list](https://kno.wled.ge/basics/compatible-hardware) on the wiki.

## ✌️ Other

Licensed under the [EUPL v1.2](https://raw.githubusercontent.com/wled-dev/WLED/main/LICENSE).  
Credits to all [contributors](https://kno.wled.ge/about/contributors/)!  
CORS proxy by [Corsfix](https://corsfix.com/).

Join the Discord server to discuss everything about WLED!

<a href="https://discord.gg/QAh7wJHrRM"><img src="https://discordapp.com/api/guilds/473448917040758787/widget.png?style=banner2" width="25%"></a>

Check out the WLED [Discourse forum](https://wled.discourse.group)!

If you'd like to reach the original creator privately: [dev.aircoookie@gmail.com](mailto:dev.aircoookie@gmail.com).

If WLED brightens up your day, you can [send a gift to Aircoookie via PayPal](https://paypal.me/aircoookie).

---

*Disclaimer:*

If you are prone to photosensitive epilepsy, we recommend you do **not** use this software.  
If you still want to try, avoid strobe, lightning or noise modes and high effect speed settings.

As per the EUPL license, no liability is assumed for any damage to you or any other person or equipment.
