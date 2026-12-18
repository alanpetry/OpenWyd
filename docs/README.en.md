[![OpenWyd • WebAssembly • WebGL2 • TMSrv](openwyd.svg)](https://alanpetry.github.io/OpenWyd/projeto/)

<p align="center">
  <a href="https://alanpetry.github.io/OpenWyd/"><strong>▶ Play solo</strong></a>　·　
  <a href="https://alanpetry.github.io/OpenWyd/projeto/#galeria">Gallery</a>　·　
  <a href="../README.md">Português</a>
</p>

OpenWyd brings the C++ client of *With Your Destiny* from Windows and DirectX to WebAssembly and WebGL2. The [solo build](../Servidor/Solo) runs the client and TMSrv in separate WebAssembly modules in one tab. They exchange game packets in memory.

[![Battle in the Dungeon](showcase/media/knight.jpg)](https://alanpetry.github.io/OpenWyd/)

## Enter the Field

Start on the third floor of the Dungeon as **Valen**, a level 200 Celestial TransKnight riding a Red Dragon. Click an enemy to attack. Use **I** to inspect the twelve spare pieces of equipment and mounts, **C** for character stats, and **Solo · Viajar** to visit six destinations. Reload to reset the session.

| Dungeon | Ice fortress |
| --- | --- |
| ![Demon Lord](showcase/media/battle.gif) | ![Berserkers](showcase/media/titan.gif) |

The first visit loads roughly 560 MB. A desktop browser with WebGL2, a keyboard and a mouse is recommended. Optimized mode uses the full viewport and keeps UI text at its authored scale. Legacy mode retains the 800 × 600 reference path.

The solo session uses the game's maps, item and skill tables, NPC spawns, combat and movement. Population is limited to the player's surroundings. Accounts, persistence, multiplayer, billing and scheduled wars are outside the demo.

## Development

Activate Emscripten 6.0.0 and run these commands from the project root with Python 3 and Node.js available.

```bash
python3 webclient/client-wasm/tools/build_wasm_dev.py verify --jobs 4
python3 Servidor/Solo/build.py
node Servidor/Solo/test.mjs
python3 webclient/client-wasm/tools/prepare_pages_site.py --field-preview
python3 -m http.server 8080 --bind 127.0.0.1 --directory webclient/client-wasm/build/pages
```

Visit [the local demo](http://127.0.0.1:8080/). From another terminal, install the webclient dependencies and Chromium to run the [browser smoke test](../webclient/client-wasm/tools/solo_smoke.mjs).

```bash
npm ci --prefix webclient
(cd webclient && npx playwright install chromium)
node webclient/client-wasm/tools/solo_smoke.mjs
```

The [comparison tools](../tools/openwyd_compare) coordinate native and WASM clients under controlled inputs and a shared clock on Windows. The [lab](../tools/openwyd_lab) automates runtime captures and performance probes. Reproducible reports with matching native captures are especially helpful for tracking visual differences.

[Assets](wasm-asset-checklist.md) · [Graphics debugging](graphics-debugging.md) · [Windows servers](windows-server-stack.md) · [Linux and Docker](linux-docker.md) · [Security](../SECURITY.md)

## Rights and notice

OpenWyd is an independent preservation and interoperability project. WYD, With Your Destiny, the original client code, names, artwork, audio and associated assets remain the property of their respective rightsholders. This project claims no affiliation or endorsement. Historical material is included for research, compatibility and preservation. Contributors are responsible for observing applicable distribution rules.

The OpenWyd-authored source changes are intended to be available under GPL-3.0 or later. This grants no rights to third-party game assets. [Cinzel](showcase/fonts/Cinzel-OFL.txt) and [Manrope](showcase/fonts/Manrope-OFL.txt) use the SIL Open Font License.
