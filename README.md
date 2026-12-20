# ChatSource

An OBS Studio plugin that adds a **Chat** source: Twitch chat rendered natively inside OBS. It needs no browser source, overlay website or login.

## Features

- **Anonymous connection**: type a channel name and you're done. It's read-only, with no OAuth.
- **Emotes**: Twitch, BetterTTV, FrankerFaceZ and 7TV, global and channel. Animated emotes and 7TV zero-width emotes are supported.
- **Badges**: broadcaster, moderator, VIP, subscriber, bits and every other Twitch badge, plus FFZ custom moderator and VIP badges.
- **Chat events**: `/me` actions, highlighted messages, reply context, and sub, resub, gift and raid alerts.
- **Moderation sync**: deleted messages, timeouts, bans and chat clears are removed live.
- **Customization**: font, colors, Twitch name colors, background, message bubbles, corner radius, padding, spacing, outline, shadow, emote and badge scale, alignment, newest-at-top or newest-at-bottom, max messages, fade-out, and fade or slide entry animations with adjustable duration. You can also hide `!commands` and ignore bots or users.
- **Test mode**: generates fake chat (badges, emotes, `/me`, replies, highlights and sub alerts) so you can style the source without a live channel.
- **Layout**: inline or stacked names (name above the message), custom text after the name, message backgrounds that fit the text, accent bars, extra line spacing and timestamps with a custom format.
- **Style Rule Editor**: a dialog (Themes & Style Rules > Open Style Rule Editor) for conditional styling. Each rule matches everyone, badges (`moderator, vip`), usernames, keywords, message types (`highlight, alert, action, reply, first`) or a regex. A matching message can get its own name color, message color, background, accent color, bold text and text size, or be hidden. Rules apply top to bottom, with lower rules winning. A preview panel in the editor shows the result live and can turn on test messages while you edit. Templates cover broadcaster, mods, VIPs, subs, first-time chatters and hiding links.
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
- `src/style-editor.cpp`: Style Rule Editor dialog and theme file handling (Qt Widgets)
- `data/locale/en-US.ini`: UI strings

## License

GPL-2.0, see [LICENSE](LICENSE).
