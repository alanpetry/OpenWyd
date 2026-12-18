<p align="center">
  <a href="https://alanpetry.github.io/OpenWyd/projeto/"><img src="docs/openwyd.svg" width="100%" alt="OpenWyd · WebAssembly, WebGL2 e TMSrv"></a>
</p>

<p align="center">
  <strong>O cliente C++ de WYD e o servidor de jogo na mesma aba.</strong>
</p>
<p align="center">
  <a href="https://alanpetry.github.io/OpenWyd/"><strong>▶ Jogar a demo solo</strong></a>　·　
  <a href="https://alanpetry.github.io/OpenWyd/projeto/">Conhecer o projeto</a>　·　
  <a href="#desenvolvimento-local">Compilar</a>　·　
  <a href="docs/README.en.md">English</a>
</p>

[![Valen enfrenta o Demon Lord com o Dragão Vermelho](docs/showcase/media/knight.jpg)](https://alanpetry.github.io/OpenWyd/)

**OpenWyd** é um projeto de preservação de *With Your Destiny*. O port leva o cliente de Windows e DirectX para WebAssembly e WebGL2. Na demo, uma segunda instância de WebAssembly executa o **TMSrv**. A cada ataque, o cliente envia um pacote, o servidor calcula o resultado e o Field exibe a resposta.

> **Para jogar**, use um computador com teclado, mouse e WebGL2. Reserve cerca de 560 MB para o primeiro acesso. Cada aba começa uma sessão independente. Recarregar a página restaura o personagem e o mundo.

## Um duelo na Dungeon

Você entra no terceiro andar da Dungeon ao lado do **Demon Lord** e dos Cavaleiros Mortais. Clique em um inimigo para atacar. Abra o inventário para trocar o martelo Kaumodaki pela Hrotti e compare os golpes. O menu **Solo · Viajar** leva a outras áreas de caça, a Armia e a Noatum.

| TransKnight Celestial · nível 200 | Personagem |
| :--- | :--- |
| ![Combate na Dungeon](docs/showcase/media/battle.gif) | [![Ficha, equipamento e inventário](docs/showcase/media/stats.jpg)](docs/showcase/media/stats.jpg) |
| **Valen** combate sobre o Dragão Vermelho. | **Melpômene +15** e doze opções de troca na mochila. |
| ![Encontro com os Titãs Berserker](docs/showcase/media/titan.gif) | ![Sobrevoo da praça de Noatum](docs/showcase/media/plaza.gif) |
| **Gelo** · Titãs Berserker | **Noatum** · Praça dos portais |

<p align="center"><a href="https://alanpetry.github.io/OpenWyd/projeto/#galeria">Ver a galeria de capturas em tamanho completo ↗</a></p>

| Controles | Ação |
| --- | --- |
| Clique esquerdo | Andar ou atacar o alvo |
| 1 a 0 e clique direito | Selecionar e usar uma habilidade |
| I e C | Abrir o inventário e a ficha do personagem |
| Solo · Viajar | Escolher um dos seis destinos |
| Exibição | Ajustar a apresentação ou alternar para o modo legado |

<details>
<summary><strong>Como a ficha foi montada e validada</strong></summary>

Valen segue a especialização **Trans**, com Armadura Crítica como única oitava habilidade. A evolução inclui Arch no nível máximo, quatro cristais, os desbloqueios de nível, três resets e a progressão Celestial e Subcelestial no teto desta versão.

| Atributo | Força | Inteligência | Destreza | Constituição |
| --- | ---: | ---: | ---: | ---: |
| Base da classe | 8 | 4 | 7 | 6 |
| Pontos distribuídos | 1.992 | 0 | 2.906 | 1.494 |
| Total | **2.000** | **4** | **2.913** | **1.500** |

O servidor calcula os 6.392 pontos disponíveis e os bônus de equipamento. Os 855 pontos de especialização ficam em 200 / 200 / 255 / 200. O custo das habilidades vem da tabela desta versão. A ficha é criada em memória e percorre o login de personagem do TMSrv antes do teleporte.

A [configuração do TK](Servidor/Solo/character.h) confere as restrições de classe, evolução, mãos e posição. O [teste do servidor](Servidor/Solo/test.mjs) envia pacotes de troca e consumo. O [teste no navegador](webclient/client-wasm/tools/solo_smoke.mjs) verifica a compatibilidade do lado do cliente, acerta um monstro e percorre os destinos.

</details>

## Por dentro do port

| Componente | O que ele faz |
| --- | --- |
| [TMProject](Projects/TMProject) | Preserva as cenas, a interface e os caminhos de entrada do cliente C++. |
| [Cliente WASM](webclient/client-wasm) | Compila com Emscripten e adapta Win32, DirectInput e Direct3D 9 ao navegador. O modo otimizado usa WebGL2 e o modo legado mantém a referência em 800 × 600. |
| [TMSrv Solo](Servidor/Solo) | Usa o [servidor de jogo](Servidor/Source/Code/TMSrv), seus mapas, geradores, IA e regras de combate. Uma fila em memória substitui a conexão de rede. |
| [Comparação no Windows](tools/openwyd_compare) | Coordena o cliente DirectX e o WASM com entradas e relógio controlados. Registra os dois lados por tick para investigar diferenças. |
| [Laboratório](tools/openwyd_lab) | Executa cenários do cliente e coleta diagnósticos de carregamento e desempenho. |

A demo concentra os geradores de NPCs em torno do jogador. Contas, persistência, outros jogadores, cobrança e calendário de guerras ficam fora da sessão. A fidelidade gráfica e os fluxos multiplayer continuam em validação.

## Desenvolvimento local

Com **Emscripten 6.0.0** ativo, Python 3 e Node.js, execute na raiz do repositório.

```bash
python3 webclient/client-wasm/tools/build_wasm_dev.py verify --jobs 4
python3 Servidor/Solo/build.py
node Servidor/Solo/test.mjs
python3 webclient/client-wasm/tools/prepare_pages_site.py --field-preview
python3 -m http.server 8080 --bind 127.0.0.1 --directory webclient/client-wasm/build/pages
```

Abra [a demo local](http://127.0.0.1:8080/) ou [a página do projeto](http://127.0.0.1:8080/projeto/). Com o servidor HTTP ativo, instale as dependências do cliente e rode o teste de navegador em outro terminal.

```bash
npm ci --prefix webclient
(cd webclient && npx playwright install chromium)
node webclient/client-wasm/tools/solo_smoke.mjs
```

## Contribuições

Para investigar uma diferença visual, informe cenário, navegador, modo de exibição e passos para reproduzir. Quando possível, inclua uma captura do cliente Windows no mesmo ponto. Priorize correções na camada de compatibilidade e preserve os dados originais.

[Inventário de assets](docs/wasm-asset-checklist.md) · [Diagnóstico gráfico](docs/graphics-debugging.md) · [Servidores Windows](docs/windows-server-stack.md) · [Linux e Docker](docs/linux-docker.md) · [Segurança](SECURITY.md)

## Direitos e créditos

Projeto independente, sem afiliação ou endosso dos titulares de WYD. *With Your Destiny*, o código original, os nomes, a arte, o áudio e os demais materiais históricos pertencem aos respectivos titulares. O repositório inclui esses materiais para pesquisa, compatibilidade e preservação. Cada colaborador deve observar as regras de distribuição aplicáveis.

As alterações de código de autoria do OpenWyd têm intenção de licenciamento sob GPL-3.0 ou posterior. Essa licença não concede direitos sobre assets de terceiros. A apresentação usa [Cinzel](docs/showcase/fonts/Cinzel-OFL.txt) e [Manrope](docs/showcase/fonts/Manrope-OFL.txt) sob a SIL Open Font License.
