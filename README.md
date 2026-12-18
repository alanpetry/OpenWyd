<a href="https://alanpetry.github.io/OpenWyd/"><img src="docs/media/header.svg" width="100%" alt="OpenWyd · Jogar no navegador"></a>

<a href="https://alanpetry.github.io/OpenWyd/"><img src="docs/media/openwyd-chrome.gif" width="100%" alt="Cliente de With Your Destiny em execução no Chrome para macOS"></a>

O **OpenWyd** leva o cliente C++ de *With Your Destiny* ao navegador com WebAssembly e os servidores **TMSrv** e **DBSrv** ao Linux. Com Docker Compose, uma VPS hospeda o cliente e executa os dois servidores.

## Servidores Linux

![Conexão do navegador ao Nginx por /ws, seguida pelo wsproxy na porta 8282, TMSrv na 8281 e DBSrv na 7514](docs/media/architecture.svg)

O [Nginx](docker/nginx.conf) serve o cliente e encaminha `/ws` ao [wsproxy](webclient/server/wyd_tcp_proxy.py). O proxy transporta os pacotes binários do WYD entre WebSocket e TCP sem alterar seu conteúdo.

- **[TMSrv](Servidor/Source/Code/TMSrv)** mantém o mundo em memória, processa movimento e combate e controla os NPCs.
- **[DBSrv](Servidor/Source/Code/DBSrv)** autentica contas e salva personagens e guildas no formato de arquivos do servidor original.

A [camada Linux](Servidor/Source/Compat) implementa as funções de temporização, mensagens e rede que dependiam do Win32. A [verificação de compatibilidade binária](Servidor/Source/Compat/layout_asserts.cpp) exige, entre outros tamanhos, 1.040 bytes para `STRUCT_MOB` e 8.792 para `STRUCT_ACCOUNTFILE`.

### Deploy com Docker Compose

```bash
git clone https://github.com/alanpetry/OpenWyd.git
cd OpenWyd
docker compose up --build -d
```

Abra [localhost:8080](http://localhost:8080). Só o serviço `web` publica uma porta no host. Os volumes `dbsrv-data`, `tmsrv-data` e `common-data` preservam os dados quando os contêineres são recriados.

Para uma VPS com proxy reverso, use o [compose.yaml](compose.yaml) e direcione o domínio ao serviço `web` na porta 80. O [guia de deploy](docs/linux-docker.md) detalha a configuração de rede, os volumes e a geração de imagens para amd64 e arm64.

## Cliente no navegador

### Direct3D 9 e WebGL 2

O Emscripten compila o [TMProject](Projects/TMProject) para WebAssembly. As cenas e animações continuam no cliente C++. A [camada gráfica](webclient/client-wasm/compat/src/win32_emscripten_stubs.cpp) traduz estados de renderização, texturas e comandos de desenho do Direct3D 9 para WebGL 2.

<img src="docs/media/webgl.gif" width="100%" alt="Renderização de terreno, personagens e efeitos em WebGL 2 no Chrome">

<details>
<summary><strong>Resolução da janela e modo legado em 800 × 600</strong></summary>

O modo otimizado ajusta a área de renderização à janela e permite mudar a escala da interface separadamente.

![Modo otimizado no Chrome](docs/media/optimized.jpg)

O modo legado mantém a resolução lógica escolhida e a proporção da tela original.

![Modo legado em 800 × 600 no Chrome](docs/media/legacy.jpg)

</details>

### Teclado, mouse e interface

O [código do navegador](webclient/client-wasm/build/link/startup_harness.html) converte as coordenadas do ponteiro para a resolução lógica do cliente. Cliques, arrastos e atalhos passam pelos mesmos controles C++ usados no Windows.

<img src="docs/media/input.gif" width="100%" alt="Janelas, arrasto e troca de equipamento no cliente web">

### Arquivos e cache

O [empacotador](webclient/client-wasm/tools/build_wasm_asset_bundle.py) recria a estrutura de diretórios que o cliente espera encontrar em disco. O navegador guarda os dados no IndexedDB e verifica os blocos de 64 MiB com SHA-256 antes de reutilizá-los.

O [build do GitHub Pages](Servidor/Solo) inclui uma versão do TMSrv em WebAssembly para testar o cliente sem conectar a uma VPS.

## Comparação com o Windows

[OpenWyd Compare](tools/openwyd_compare) controla o relógio e as entradas dos dois clientes. Cada quadro do DirectX tem um identificador que permite localizar o quadro correspondente no WebGL.

[OpenWyd Lab](tools/openwyd_lab) reproduz cenários com os mesmos pacotes nos dois clientes. No quadro 21 de `field_move`, é possível comparar a transição da corrida para a posição de repouso. A ferramenta salva as duas capturas, a diferença pixel a pixel e as métricas em JSON.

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
