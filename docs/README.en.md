<p align="center">
  <img src="../webclient/client-wasm/assets/openwyd.svg" width="390" alt="OpenWyd">
</p>

[![WYD running in Google Chrome on macOS](media/browser.gif)](https://alanpetry.github.io/OpenWyd/)

<p align="center">
  <a href="https://alanpetry.github.io/OpenWyd/"><strong>▶ Try it in your browser</strong></a>
</p>

**OpenWyd** ports the *With Your Destiny* client to the browser and **TMSrv** and **DBSrv** to Linux. Docker Compose lets you host all three on a single VPS.

## Browser client

Emscripten compiles the [C++ client](../Projects/TMProject) to WebAssembly. The [compatibility layer](../webclient/client-wasm/compat) maps Direct3D 9 calls to WebGL 2 and forwards mouse and keyboard events to the game.

## Linux servers with Docker

```text
Browser ── WebSocket ──▶ Nginx /ws ──▶ wsproxy ── TCP ──▶ TMSrv ──▶ DBSrv
```

[TMSrv](../Servidor/Source/Code/TMSrv) handles movement, combat and NPCs. [DBSrv](../Servidor/Source/Code/DBSrv) authenticates accounts and saves characters and guilds to disk. [Compose](../compose.yaml) keeps those files on persistent volumes and the server ports on the internal network.

Run `docker compose up --build -d` at the repository root and open [localhost:8080](http://localhost:8080). Before deploying to a VPS, review the [network and volume configuration](linux-docker.md) and [security notes](../SECURITY.md).

The [GitHub Pages build](../Servidor/Solo) uses a WebAssembly adaptation of TMSrv so it can run without a VPS.

## Windows client comparison

[OpenWyd Compare](../tools/openwyd_compare) sends the same inputs to both clients and compares frames at matching simulation ticks. [OpenWyd Lab](../tools/openwyd_lab) measures loading time and rendering performance in the browser.

[Build and test commands](../README.md#comparação-com-o-cliente-windows) · [Graphics diagnostics](graphics-debugging.md) · [Asset inventory](wasm-asset-checklist.md)

---

[Português](../README.md) · [Credits and rights](credits.md)
