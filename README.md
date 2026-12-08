# SSNE-RECOOP-Native

An unofficial native Windows port of **Serious Sam: Next Encounter** (2004), built around online co-op, competitive multiplayer, and an expanded campaign. The launcher builds the game locally from your own supported GameCube disc image. No emulator is required.

[Download for Windows x64](https://github.com/Master290600/SSNE-Native-Multiplayer/releases/latest) · [Multiplayer guide](docs/NATIVE-MULTIPLAYER-MENU.md) · [Map Editor guide](docs/MAP-EDITOR.md)

## What you can play

- **Extended campaign:** 42 stages instead of 32. The ten Lost Levels are part of the main route through Rome, China, and Atlantis. Choose **Extended** in the campaign's level selection. Completing a stage unlocks the next one for the profile that started the campaign.
- **Online multiplayer:** Host co-op, Deathmatch, Hold the Flag, or Pass the Bomb. Join by Internet invitation code, LAN browser, or host address and PIN. Network play includes in-game chat.
- **Local split-screen:** Play two-player co-op or up to four players in supported competitive modes.
- **PC controls and display options:** Remappable keyboard and mouse controls, gamepad support, a weapon wheel, and 16:9 or 21:9 widescreen.
- **Map Editor (alpha):** Edit existing levels, place enemies and props, create triggers, and test changes in-game without overwriting the original map. Press **F1** in the editor for guided practice.

## Install on Windows

You need Windows x64, an OpenGL 3.3-capable GPU, and an image of your own **European PAL GameCube disc** (`G3BP9G`, revision 0). The game supports English, German, and French. Supported image formats include ISO, GCM, RVZ, WIA, GCZ, and CISO. The NTSC GameCube disc is not supported by this release.

1. Open the [latest stable release](https://github.com/Master290600/SSNE-Native-Multiplayer/releases/latest) and download the **SSNE-RECOOP-Native Windows x64 ZIP** from **Assets**. Skip the source archives and separate HD ZIPs for the base install.
2. Extract the entire archive to a short, writable path such as `C:\Games\SSNE`. Keep the files and folders together.
3. Open `SSNE-RECOOP-Native.exe`, select your GameCube image, and choose **Install Game** or **Build Game**.
4. Choose **Play** when the build is ready.

**Updating?** Back up your saves and settings, then follow the instructions in the new release notes. After updating the standalone launcher, choose **Update Game**. Use the same release on all PCs in a multiplayer session.

**Using RecompLauncher?** Use **Easy Setup** with the same PAL GameCube image, then choose **Play**. After updating, rerun **Easy Setup** if the release notes call for it. The standalone ZIP above is available without RecompLauncher.

### Optional PS2 content and HD assets

| Add-on | How to enable it |
| --- | --- |
| **PS2 multiplayer maps and skins** | In the standalone launcher, use **Select PS2 PAL ISO** and select an image of your own supported European PS2 disc (`SLES-52450`), then build the game. In RecompLauncher, supply it as the optional PS2 input. The import adds 15 multiplayer maps and six player skins. A PS2 image does not replace the GameCube image. |
| **PAL HD pack** | Enable the optional HD download in the standalone launcher or Easy Setup. Open **F12 > HD** to control textures, weapons, and hands. Restart the game after changing weapon or hand models. Use the compatible pack linked in the release notes. |

## Play with friends

- **Internet:** Open the network multiplayer menu and choose **Host game > Internet game > Create invite**. In the lobby, open **Connection > Invitation code** and share the full code. Your friends choose **Join game > Invitation code** and paste it. The code only works for that host session.
- **LAN or direct connection:** Use **Join game > Find LAN games**, or enter the host's address and six-digit PIN.
- **Same PC:** Choose **Local play** from the multiplayer menu.

Internet invite connectivity depends on both networks. Restrictive NAT or blocked UDP may require a TURN relay; no relay account is bundled. See the [multiplayer guide](docs/NATIVE-MULTIPLAYER-MENU.md) for connection details and [bot documentation](docs/GAME-BOTS.md) for AI limitations. Bots and Survival may still have bugs.

## Handy shortcuts

| Key | Action |
| --- | --- |
| **F12** | Open settings for controls, graphics, audio, language, and HD options |
| **F8** | Cycle aspect ratios |
| **F11** or **Alt+Enter** | Toggle fullscreen |
| **Hold Q** | Open the weapon wheel with the default keyboard layout |
| **T** | Open chat during a network match |

## Help and development

- [Build from source](docs/BUILDING.md)
- [Changelog](data/release/CHANGELOG.txt)
- [Credits and third-party notices](docs/CREDITS.md)
- [Report an issue](https://github.com/Master290600/SSNE-Native-Multiplayer/issues). Include your release version, the steps to reproduce the issue, and whether it happens in single-player, local multiplayer, LAN, or an Internet session. For build failures, check `build-kit/work/logs/`.

## License

This is an unofficial fan project. It is not affiliated with or endorsed by the game's developers, publishers, or platform holders. See [The Unlicense](LICENSE.txt) for the project's software license and [Credits](docs/CREDITS.md) for its scope and third-party notices.

The base download requires your own game disc image. Game content belongs to its respective rights holders. Do not upload disc images, extracted game data, or the game executable generated from your disc.
