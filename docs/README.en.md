<a href="https://alanpetry.github.io/OpenWyd/"><img src="media/header-en.svg" width="100%" alt="OpenWyd · Play in your browser"></a>

<a href="https://alanpetry.github.io/OpenWyd/"><img src="media/openwyd-chrome.gif" width="100%" alt="With Your Destiny running in Chrome on macOS"></a>

**OpenWyd** brings the C++ client of *With Your Destiny* to the browser with WebAssembly and ports **TMSrv** and **DBSrv** to Linux. Docker Compose lets a single VPS serve the client and run both servers.

## Linux servers

![Nginx forwards /ws to wsproxy on port 8282, which connects to TMSrv on 8281 and then DBSrv on 7514](media/architecture.svg)

[Nginx](../docker/nginx.conf) serves the client and forwards `/ws` to [wsproxy](../webclient/server/wyd_tcp_proxy.py). The proxy carries WYD's binary packets between WebSocket and TCP without changing the payload.

- **[TMSrv](../Servidor/Source/Code/TMSrv)** manages the game world, movement, combat and NPCs.
- **[DBSrv](../Servidor/Source/Code/DBSrv)** authenticates accounts and stores characters and guilds in the original file format.

The [Linux compatibility layer](../Servidor/Source/Compat) implements the timers, messages and socket calls that relied on Win32. [Compile-time checks](../Servidor/Source/Compat/layout_asserts.cpp) protect the wire and file layouts, including the 1,040-byte `STRUCT_MOB` and 8,792-byte `STRUCT_ACCOUNTFILE`.

### Deploy with Docker Compose

```bash
git clone https://github.com/alanpetry/OpenWyd.git
cd OpenWyd
docker compose up --build -d
```

Open [localhost:8080](http://localhost:8080). Only `web` publishes a host port. The `dbsrv-data`, `tmsrv-data` and `common-data` volumes preserve data when containers are replaced.

For a VPS behind a reverse proxy, use [compose.yaml](../compose.yaml) and route traffic to the `web` service on port 80. The [deployment guide](linux-docker.md) covers networking, persistent storage and image builds for amd64 and arm64.

## Browser client

### Direct3D 9 and WebGL 2

Emscripten compiles [TMProject](../Projects/TMProject) to WebAssembly. The C++ client still handles scenes and animations. The [graphics layer](../webclient/client-wasm/compat/src/win32_emscripten_stubs.cpp) maps Direct3D 9 render states, textures and draw calls to WebGL 2.

<img src="media/webgl.gif" width="100%" alt="Terrain, characters and effects in WebGL 2 on Chrome">

<details>
<summary><strong>Window resolution and the 800 × 600 legacy mode</strong></summary>

Optimized mode fits the window and lets the interface scale independently.

![Optimized rendering on Chrome](media/optimized.jpg)

Legacy mode preserves the selected logical resolution and original aspect ratio.

![Legacy 800 × 600 mode on Chrome](media/legacy.jpg)

</details>

### Keyboard, mouse and interface

The [browser input code](../webclient/client-wasm/build/link/startup_harness.html) converts pointer coordinates to the client's logical resolution. The same C++ controls handle clicks, drags and keyboard shortcuts on the web and on Windows.

<img src="media/input.gif" width="100%" alt="Window handling, drag and drop and equipment changes in the browser">

### Asset loading and caching

The [asset packager](../webclient/client-wasm/tools/build_wasm_asset_bundle.py) recreates the file system the client expects on disk. The browser caches 64 MiB blocks in IndexedDB and uses SHA-256 to check them before reuse.

The [GitHub Pages build](../Servidor/Solo) includes a WebAssembly version of TMSrv for testing without a VPS.

## Comparing the Windows and web clients

[OpenWyd Compare](../tools/openwyd_compare) controls both clocks and input streams. Matching frame identifiers pair DirectX frames with their WebGL counterparts.

[OpenWyd Lab](../tools/openwyd_lab) plays the same packets on each client. Frame 21 of `field_move` covers the transition from running to idle. The lab saves both captures, a pixel diff and JSON metrics.

<details>
<summary>Build and test the web client</summary>

With Emscripten 6.0.0, Python 3 and Node.js, run these commands at the repository root.

```bash
python3 webclient/client-wasm/tools/build_wasm_dev.py verify --jobs 4
python3 Servidor/Solo/build.py
node Servidor/Solo/test.mjs
python3 webclient/client-wasm/tools/prepare_pages_site.py --field-preview
python3 -m http.server 8080 --bind 127.0.0.1 --directory webclient/client-wasm/build/pages
```

Run the loading and integration tests from another terminal.

```bash
npm ci --prefix webclient
(cd webclient && npx playwright install chromium)
node webclient/client-wasm/tools/solo_loading_smoke.mjs
node webclient/client-wasm/tools/solo_smoke.mjs
```

[Graphics diagnostics](graphics-debugging.md) · [Asset inventory](wasm-asset-checklist.md)

</details>

---

[Português](../README.md) · [Credits and rights](credits.md)
