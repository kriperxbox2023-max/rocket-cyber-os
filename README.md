# M5 CYBER-OS (ROCKET)

Made in Russia | Full English & Russian support (built-in RU/EN keyboard layout in chat).

An all-in-one firmware for the **M5Stack Cardputer / Cardputer ADV**: an AI terminal that can search the web,
a virtual pet, eight games, a toolbox, clock/calendar/weather and a Wi-Fi manager, wrapped in a smooth,
animated icon menu. One sketch, no PC needed after flashing.

> **ROCKET** is the name of the built-in AI persona and the little orange mascot. You can change the personality
> in `config.json` (`system_prompt`).

## Features

| | |
|---|---|
| **ROCKET AI** | Streaming chat with any OpenAI-compatible API (OpenRouter by default). Long-term memory (`/remember`, `/learn`), calendar and task awareness, current date/time and weather in every request, optional live web search. |
| **ROCKET Pet** | A virtual pet with the ROCKET mascot body: feed, play, sleep, wash, heal; shop with levels, a crown, glasses and a bow tie. Earn coins by playing the games. |
| **Games** | Snake, Tetris, Race, Pong, Flappy Rocket, Rocket Run (platformer), Breakout, 2048. High scores, difficulty levels, particles, and ROCKET's comment after every loss. |
| **Clock & Calendar** | NTP clock, events (`calendar.txt`), weather (Open-Meteo, no API key). Past events disappear automatically. |
| **Tools** | Calculator, timer, dice / coin / magic ball, system info. |
| **Wi-Fi Manager** | Scan, connect, remember networks, hidden SSIDs, auto-connect to the strongest known network, captive-portal detection. |
| **Polish** | Anti-aliased graphics, animated boot screen and menu, screen fades, battery-saving dim. |

## Hardware

* M5Stack Cardputer or Cardputer ADV
* microSD card, **FAT32** (required: all settings and saves live on it)

## Build and flash (Arduino IDE)

1. Install **Arduino IDE 2.x**.
2. Boards Manager: install **M5Stack** (>= 3.2.2) and select board **M5Cardputer**.
3. Library Manager: install **M5Cardputer** (>= 1.1.0), **M5Unified**, **M5GFX** and **ArduinoJson** (v7 or newer).
4. Open `CyberOS/CyberOS.ino` (the folder name must match the sketch name).
5. Build and upload over USB-C. Alternatively use *Sketch > Export compiled binary* and start the `.bin` from
   a launcher such as M5Launcher.

If the build stops on `fillSmoothRoundRect`, `fillSmoothCircle` or `drawWideLine`, set `#define AA_SMOOTH 0`
near the top of the sketch (this disables anti-aliased shapes only).

## First run

1. Put the SD card in and power on. A template `/config.json` is created on the card.
2. Power off, put the card in your computer, and edit `config.json` (see `config.example.json`):
   at least `ssid`, `password` and `api_key`.
3. Insert the card and boot again. The menu header shows `SD` and Wi-Fi status dots.

Wi-Fi networks can also be added on the device in **Wi-Fi Manager**; they are saved in `/wifi.json`.

### Configuration reference (`config.json`)

| Key | Default | Meaning |
|---|---|---|
| `ssid`, `password` | empty | Primary Wi-Fi network |
| `api_key` | empty | API key of your LLM provider |
| `api_url` | OpenRouter chat completions URL | Any OpenAI-compatible `/chat/completions` endpoint |
| `model` | `anthropic/claude-sonnet-5.5` | Model ID as your provider names it |
| `max_tokens` | 1000 | Reply length limit |
| `provider_sort` | empty | Optional provider routing hint (Polza: `"price"`) |
| `stream` | true | Show the reply as it is generated |
| `comments` | true | ROCKET comments on finished game rounds |
| `web_search` | true | Let the model search the web by itself (**Polza only**, see below) |
| `wifi_autoconnect` | true | Connect at power-on |
| `greeting` | true | One-line greeting when you open the chat |
| `tz_hours` | 0 | UTC offset in hours (clock, "good morning" logic) |
| `dim_s` | 60 | Dim the screen after N seconds without key presses (0 = never; chat waits 3x longer) |
| `lat`, `lon`, `city` | 0, 0, "" | Weather location. If empty, location is estimated from your IP |
| `price_in`, `price_out` | 5.7 / 21.9 | Price per 1M input/output tokens, **in your own currency**, only used to estimate spending |
| `system_prompt` | generic ROCKET | The persona. Edit freely |

Notes: `/web on|off` and the spending counter are stored in `/scores.json` and override `config.json`.

### Providers

OpenRouter (default) and any other OpenAI-compatible API providers (OpenAI, DeepSeek, Groq, local LLMs, etc.) work for chat, comments, memory, and more. Just change `api_url`, `api_key`, and `model` in `config.json` to match your chosen service. Model-driven web search works on providers that support server-side search tools.

## Controls

The four keys with arrows printed on them: `;` up, `,` left, `.` down, `/` right.
**In the menu, games and the pet screen they work without Fn.** In chat and text-entry screens hold **Fn** (otherwise they type characters).

| Where | Keys |
|---|---|
| Anywhere | **Fn + Del** (or Fn + `` ` ``) back to menu |
| Menu | arrows move, **Enter** opens, **1-9 / 0** open an app directly, **D** cycles difficulty |
| Games | **P** pause, **Enter/Space** restart after game over |
| Snake / 2048 | arrows |
| Tetris | left/right move, down soft drop, up rotate, **Space** hard drop |
| Race / Pong | left/right (Race), up/down (Pong) |
| Flappy | **Space**, Enter or up |
| Rocket Run | left/right run, **Space** or up jump (stomp enemies, grab coins) |
| Breakout | left/right, **Space** launches the ball |
| Pet | left/right select, **Enter** act, **1-6** direct, shop: up/down, **Del** exit |
| Clock | **R** resync time and weather |
| Tools | **Tab** switches tabs. Calculator: type, Enter, Del. Timer: **1-6** preset, Enter start/pause, Del reset. Dice: **1-4** |
| Wi-Fi Manager | up/down, **Enter** connect, **F** forget, **R** rescan, **H** hidden network, **Tab** back |
| Chat | **Tab** switch RU/EN layout, **Fn + ;** / **Fn + .** scroll, Enter send |

## Chat commands (use the EN layout)

`/help` `/clear` `/memory` `/remember <text>` `/forget [N]` `/learn` `/todo <text>` `/todos` `/ok N`
`/note <text>` `/notes` `/weather` `/roast` `/time` `/event DD.MM [HH:MM] <text>` `/events` `/done N`
`/news [topic]` `/web <question>` `/web on|off` `/status` `/cost [reset]` `/bright 1-9` `/wifi on|off`

* **Memory**: `memory.txt` is plain text (one fact per line) and is included in every request. `/learn` lets
  the model extract durable facts from the recent conversation. See `memory.example.txt`.
* **Calendar**: `/event 25.12 10:30 Dentist` (or `today` / `tomorrow`). Events before today are removed.
* **Conversation history** older than 12 hours is dropped automatically.

## Files on the SD card

`config.json` `wifi.json` `memory.txt` `scores.json` (scores, spending counter, `/web` switch, brightness)
`chat_history.json` `pet.json` `calendar.txt` `todo.txt` `notes.txt`

## Privacy and security

* `config.json` and `wifi.json` store your **Wi-Fi password and API key in plain text**. Do not commit them
  (`.gitignore` already excludes them) and use an API key with a spending limit.
* Everything ROCKET knows (memory, calendar, tasks, weather, recent chat) is sent to your LLM provider with each request.
* Without `lat`/`lon` the weather feature asks `ip-api.com` (plain HTTP) for your approximate location.
  Set `lat` and `lon` yourself to avoid that.
* Fresh devices start with an **empty** memory, so ROCKET knows nothing about you until you tell it.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `SD:NO` in the menu | Use a FAT32 card (<= 32 GB is safest), reseat it. The sketch retries at 25, 10 and 4 MHz |
| `CFG ERR` | `config.json` is not valid JSON (missing comma/quote). Compare with `config.example.json` |
| HTTP 400 "model not found" | Check the exact model ID for your provider |
| No time / weather | Needs Wi-Fi; set `tz_hours` for your time zone |
| Phone hotspot will not connect | Use 2.4 GHz and WPA2-Personal, Latin SSID/password, keep the hotspot screen open |
| Network asks for a login page | Captive portals cannot be used from the device. Use a phone hotspot or ask the admin to whitelist the MAC shown in Wi-Fi Manager |

> **Supported Devices & Roadmap:** Currently compatible with **M5Stack Cardputer / Cardputer ADV** (ESP32-S3). Support for other M5Stack devices and platforms is coming soon!



## Status and credits

A hobby project. The sketch is compile-checked against stubs of the Arduino/M5 APIs, but not every board and
library version has been tested. Issues and pull requests are welcome.
Developed with the help of Claude (Anthropic).


