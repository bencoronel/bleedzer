<p align="center"><img src="https://raw.githubusercontent.com/bencoronel/bleedzer/master/assets/icons/bleedzer.svg" width="112" alt=""></p>

<h1 align="center">Bleedzer</h1>

<p align="center">An unofficial Deezer player for Linux and Windows, written in <a href="https://github.com/anomalyco/blood">Blood</a>.</p>

<p align="center">
  <a href="#install">Install</a> · <a href="#shortcuts">Shortcuts</a> · <a href="#build">Build</a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/bencoronel/bleedzer/master/docs/home.png" alt="The start page in the dark theme"></p>

> [!WARNING]
> Not affiliated with or endorsed by Deezer. Bleedzer uses private interfaces: it may go against Deezer's terms of use and can stop working at any time. Use it at your own risk.

## Features

- Search, Flow, mixes, podcasts and live radio
- Favorites and playlists you can edit and reorder
- Right-click menus, picking several songs, dragging them to a playlist or the queue, and undo
- Synced lyrics
- Media keys, notifications and a tray icon
- Light and dark themes, in English and Spanish

Whole songs need a Deezer account, within the limits of its plan. Without one you get 30-second previews. There are no downloads.

| Album, in the light theme | Lyrics | Queue |
| :---: | :---: | :---: |
| <img src="https://raw.githubusercontent.com/bencoronel/bleedzer/master/docs/album.png" alt="An album in the light theme"> | <img src="https://raw.githubusercontent.com/bencoronel/bleedzer/master/docs/lyrics.png" alt="Lyrics that follow the song"> | <img src="https://raw.githubusercontent.com/bencoronel/bleedzer/master/docs/queue.png" alt="The queue, beside a playlist"> |

<sub>The music in the screenshots is made up.</sub>

## Install

### Linux

For x86-64 Linux from about 2024 or later, with a Vulkan driver and PulseAudio or PipeWire (with `pipewire-pulse`).

1. Install the libraries:

   ```sh
   # Debian, Ubuntu
   sudo apt install libpulse0 libcurl4 libxcb-randr0 libsecret-tools xdg-utils libvulkan1
   # Fedora
   sudo dnf install pulseaudio-libs libsecret xdg-utils vulkan-loader
   # openSUSE
   sudo zypper install libpulse0 secret-tool xdg-utils libvulkan1
   # Arch
   sudo pacman -S --needed libpulse libsecret xdg-utils vulkan-icd-loader
   ```

2. Download `bleedzer-linux-x86_64.tar.gz` from the [latest release](../../releases/latest), then:

   ```sh
   tar -xzf bleedzer-linux-x86_64.tar.gz
   cd bleedzer-linux-x86_64
   tools/install.sh
   ```

It updates itself. To uninstall, run `tools/install.sh --remove`.

### Windows

For x86-64 Windows 10 or 11.

1. Download `bleedzer-windows-x86_64.zip` from the [latest release](../../releases/latest) and extract it where you want to keep it.
2. Open `bin\bleedzer.exe`. It is not signed, so Windows may warn: **More info**, then **Run anyway**.

It updates itself. To uninstall, sign out and delete the folder.

## Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Play or pause |
| `←` / `→` | Back or forward 5 seconds |
| `Ctrl` + `←` / `→` | Previous or next song |
| `Ctrl` + `↑` / `↓` | Volume |
| `M` / `S` / `R` | Mute / shuffle / repeat |
| `L` / `Q` | Lyrics / queue |
| `Ctrl` + `K` or `/` | Search |
| `Alt` + `←` / `→` | Back and forward between pages |
| `Ctrl` + `B` | Fold the sidebar |
| `Ctrl` + `N` | New playlist |
| `Ctrl` + `,` | Settings |
| `Ctrl` + `+` / `-` / `0` | Interface size |
| `?` | All the shortcuts |

In a list of songs:

| Key | Action |
| --- | --- |
| `Ctrl` + click, `Shift` + click | Pick one more, or up to there |
| `Ctrl` + `A` | Pick all |
| `Enter` | Play |
| `Del` | Remove from your playlist or the queue |
| `Alt` + `↑` / `↓` | Move in your playlist or the queue |
| `Shift` + `F10` | Open the menu |
| `Ctrl` + `Z` | Undo |

On a button you reached with `Tab`, `Space` presses it.

## Privacy

- You sign in on Deezer's page, in your browser. The session stays in your system keyring, or in the Credential Manager on Windows.
- Your library is cached in `~/.cache/bleedzer`, or `%LOCALAPPDATA%\bleedzer` on Windows, until you sign out.
- No analytics. Deezer is told what you play, as in its own player, and GitHub is asked for new versions.
- Errors are written to `bleedzer.log`, beside the cache, with the names of songs that failed but never your session. It holds 512 KB at most, and is sent nowhere.

## Build

You need Blood 0.0.30 in `~/.blood`, clang 19 or later, the development files of FFmpeg 5.1 or later, and the libraries listed in [the build workflow](.github/workflows/build.yml).

```sh
sudo tools/setup.sh    # once: installs wgpu-native in /usr/local
. ./env.sh
blood pkg fetch
tools/check.sh         # the tests, the lint and the rules of this repository
tools/install.sh
```

Windows is built from Linux too, with clang, lld, llvm, bsdtar, rsvg-convert and ImageMagick, and tried in Wine. The first script downloads Microsoft's SDK, under [its license](https://go.microsoft.com/fwlink/?LinkId=2086102).

```sh
tools/windows/sdk.sh --accept-license    # once
tools/windows/deps.sh                    # once: curl and FFmpeg
tools/windows/test.sh                    # sound and desktop, in Wine
tools/windows/package.sh                 # out/bleedzer-windows-x86_64.zip
```

**Mac is experimental: nobody has built or tried Bleedzer on one yet**, and there are no downloads for it. The code is for Apple silicon. It needs Apple Clang 17 or later: `sudo tools/ffmpeg.sh /usr/local`, then `tools/mac/package.sh`.

### Releases

Pushing a tag `vX.Y.Z` builds both systems, signs the packages the updater takes and publishes them. An unsigned version is never published: the workflow stops without the key. Once, before the first one:

```sh
tools/sign.sh --new-key    # the private key stays in ~/.config/bleedzer-release, the public one goes into app/update.blood
```

Commit the public key, run the `gh secret set` command it prints, and keep a copy of the private key: without it, no installed program can be updated.

## License

[MIT](LICENSE). The [Inter](https://github.com/rsms/inter) typeface is under the [SIL Open Font License](assets/fonts/LICENSE.txt). The downloads include [FFmpeg](https://ffmpeg.org), under the LGPL 2.1 or later, and other libraries: their licenses are in the `licenses` folder.
