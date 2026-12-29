# CHAPOLIN COLORADO: ARENA DE COMBATE — base PS2

Projeto inicial homebrew para PlayStation 2, preparado para compilar pelo GitHub Actions usando a imagem `ps2dev/ps2dev`.

> **Estado atual:** protótipo de inicialização e leitura básica do controle. Ainda não é um jogo 3D completo: renderizador, modelos 3D, animações, câmera, colisões e sistema de combate serão implementados nas próximas etapas.

## Como gerar o ELF pelo GitHub

1. Crie um repositório no GitHub.
2. Extraia este ZIP e envie **o conteúdo da pasta** para a raiz do repositório (incluindo a pasta oculta `.github`).
3. Faça `Commit changes`.
4. Abra a aba **Actions** no GitHub.
5. Entre em **Build Chapolin PS2 ELF** e aguarde o workflow terminar.
6. Em **Artifacts**, baixe `chapolin-arena-ps2-elf`.
7. Extraia o ZIP do artifact. O arquivo gerado será `chapolin_arena.elf`.

Também é possível iniciar a compilação manualmente em Actions → Build Chapolin PS2 ELF → Run workflow.

## Estrutura

- `.github/workflows/build.yml`: compilação automática no GitHub Actions.
- `src/main.c`: entrada do programa e inicialização do controle.
- `include/game.h`: estruturas do lutador e das três evoluções.
- `Makefile`: configuração de compilação EE pelo PS2SDK.
- `assets/models/`: modelos 3D (ainda vazio).
- `assets/textures/`: texturas (ainda vazio).

## Identidade visual planejada

- Básica: uniforme vermelho/amarelo e efeitos roxos.
- Evolução 2: uniforme vermelho/amarelo e efeitos vermelhos.
- Evolução 3: corpo dourado, escudo do peito vermelho e efeitos dourados.

## Controles planejados

- Analógico/direcional: movimentação.
- X: pulo e duplo pulo.
- Quadrado: marreta biônica.
- Triângulo: corneta paralisadora.
- R1: dash.
- L1: evolução.

Os controles e a jogabilidade ainda precisam ser implementados e testados no hardware/emulador.
