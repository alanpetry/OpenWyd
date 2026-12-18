<p align="center">
  <img src="webclient/client-wasm/assets/openwyd.svg" width="390" alt="OpenWyd">
</p>

[![Cliente de WYD rodando no Google Chrome para macOS](docs/media/browser.gif)](https://alanpetry.github.io/OpenWyd/)

<p align="center">
  <a href="https://alanpetry.github.io/OpenWyd/"><strong>▶ Teste agora no navegador</strong></a>
</p>

**OpenWyd** leva o cliente de *With Your Destiny* ao navegador e os servidores **TMSrv** e **DBSrv** ao Linux. Com Docker Compose, uma VPS pode hospedar o cliente e os dois servidores.

## Cliente no navegador

O Emscripten compila o [cliente C++](Projects/TMProject) para WebAssembly. A [camada de compatibilidade](webclient/client-wasm/compat) traduz as chamadas de Direct3D 9 para WebGL 2 e entrega os eventos de teclado e mouse ao código do jogo.

## Servidores Linux com Docker

```text
Navegador ── WebSocket ──▶ Nginx /ws ──▶ wsproxy ── TCP ──▶ TMSrv ──▶ DBSrv
```

O [TMSrv](Servidor/Source/Code/TMSrv) processa movimento, combate e NPCs. O [DBSrv](Servidor/Source/Code/DBSrv) autentica contas e grava personagens e guildas em arquivos. O [Compose](compose.yaml) mantém esses dados em volumes e deixa as portas dos servidores na rede interna.

Na raiz do repositório, execute `docker compose up --build -d` e abra [localhost:8080](http://localhost:8080). Para publicar em uma VPS, consulte a [configuração de rede e volumes](docs/linux-docker.md) e as [orientações de segurança](SECURITY.md).

O [build do GitHub Pages](Servidor/Solo) usa uma adaptação do TMSrv em WebAssembly para funcionar sem uma VPS.

## Comparação com o cliente Windows

O [OpenWyd Compare](tools/openwyd_compare) aplica as mesmas entradas aos dois clientes e compara quadros do mesmo instante da simulação. O [laboratório](tools/openwyd_lab) mede o tempo de carregamento e o desempenho do cliente web.

<details>
<summary>Compilar e testar o cliente web</summary>

Com Emscripten 6.0.0, Python 3 e Node.js, execute na raiz do repositório.

```bash
python3 webclient/client-wasm/tools/build_wasm_dev.py verify --jobs 4
python3 Servidor/Solo/build.py
node Servidor/Solo/test.mjs
python3 webclient/client-wasm/tools/prepare_pages_site.py --field-preview
python3 -m http.server 8080 --bind 127.0.0.1 --directory webclient/client-wasm/build/pages
```

Em outro terminal, rode os testes de carregamento e de integração.

```bash
npm ci --prefix webclient
(cd webclient && npx playwright install chromium)
node webclient/client-wasm/tools/solo_loading_smoke.mjs
node webclient/client-wasm/tools/solo_smoke.mjs
```

[Diagnóstico gráfico](docs/graphics-debugging.md) · [Inventário de arquivos](docs/wasm-asset-checklist.md)

</details>

---

[English](docs/README.en.md) · [Créditos e direitos](docs/credits.md)
