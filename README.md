# ChatSource

An OBS Studio plugin that adds a **Chat** source: Twitch chat rendered natively inside OBS. It needs no browser source, overlay website or login.

## Features

- **Anonymous connection**: type a channel name and you're done. It's read-only, with no OAuth.
- **Emotes**: Twitch, BetterTTV, FrankerFaceZ and 7TV, global and channel. Animated emotes and 7TV zero-width emotes are supported.
- **Badges**: broadcaster, moderator, VIP, subscriber, bits and every other Twitch badge, plus FFZ custom moderator and VIP badges.
- **Chat events**: `/me` actions, highlighted messages, reply context, and sub, resub, gift and raid alerts.
- **Moderation sync**: deleted messages, timeouts, bans and chat clears are removed live.
- **Customization**: the OBS properties panel covers the basics. The **Style Editor** (Themes & Style Rules > Open Style Editor) exposes every look property in four tabs:
  - **Text**: font, color, bold, size, letter and line spacing, outline, and a shadow with offset and blur.
  - **Names & Badges**: a separate name font, Twitch or fixed name colors, a minimum brightness for dark names, uppercase names, a background pill, inline or stacked placement, the text after the name, badges, and timestamps.
  - **Message Box**: background or gradient (any angle), highlight color, border, corner radius, padding, side margin, a blurred drop shadow, an accent bar on any side, opacity, fit-to-text width and alignment.
  - **Canvas & Animation**: background, direction, spacing, fading out the oldest edge, entry animations (fade, slide, slide up, pop) with duration, and fade or slide exit animations. You can also hide `!commands` and ignore bots or users from the panel.
- **Test mode**: generates fake chat (badges, emotes, `/me`, replies, highlights and sub alerts) so you can style the source without a live channel.
- **Layout**: inline or stacked names (name above the message), custom text after the name, message backgrounds that fit the text, accent bars, extra line spacing and timestamps with a custom format.
- **Style rules**: in the same editor, rules match everyone, badges (`moderator, vip`), usernames, keywords, message types (`highlight, alert, action, reply, first`) or a regex. A rule can override any message style property or hide the message. Rules apply top to bottom, with lower rules winning. A preview panel shows every change live, including on messages already on screen, and can turn on test messages. Templates cover broadcaster, mods, VIPs, subs, first-time chatters and hiding links.
- **Themes**: built-in presets (Default, Bubble, Minimal, Compact) tweak the current look. You can also save the whole look, rules included, as a theme, import theme files from others, and open the themes folder. Saved themes appear in the theme list.

## How it works

Each Chat source runs a worker thread that connects to Twitch IRC (`irc.chat.twitch.tv`, TLS) and loads emotes and badges from these APIs:

| Data | Source |
| --- | --- |
| Badges | `api.ivr.fi` (public, no auth) |
| BTTV | `api.betterttv.net` |
| FFZ | `api.frankerfacez.com` |
| 7TV | `7tv.io` |

Messages are laid out and drawn with Qt (`QPainter`) into a premultiplied frame, which is uploaded to an OBS texture. Each message is cached as a bitmap, so only animated emotes, fades and entry animations are redrawn, at about 30 fps.

## Building

This repository uses the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate) build system. CI builds Windows, macOS and Ubuntu packages through GitHub Actions.

Local Linux build (Ubuntu 24.04):

```sh
sudo apt install libobs-dev qt6-base-dev qt6-image-formats-plugins
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
```

On Windows and macOS, use the CMake presets (`cmake --preset windows-x64` / `cmake --preset macos`). They download OBS sources, obs-deps and Qt6 automatically.

## Source layout

- `src/chat-source.cpp`: OBS source registration, settings UI, theme presets and texture upload
- `src/chat-worker.cpp`: IRC client, emote and badge providers, style rules, image decoding, layout and compositing
- `src/style-editor.cpp`: Style Editor dialog (built from the style schema in `chat-worker.cpp`) and theme file handling (Qt Widgets)
- `data/locale/en-US.ini`: UI strings

## License

GPL-2.0, see [LICENSE](LICENSE).
