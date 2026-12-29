# Chapolin Colorado: Arena de Combate — projeto inicial PS2

Este pacote é um **esqueleto de desenvolvimento**, não um jogo completo nem um ELF pronto.
Foi organizado para começar um projeto homebrew de PlayStation 2 com PS2SDK.

## Estrutura

- `src/main.c`: entrada do programa, inicialização do controle e loop principal.
- `include/game.h`: estados, personagem e evoluções.
- `Makefile`: configuração inicial para compilar com PS2SDK.
- `assets/models/`: local para modelos 3D (`.obj` como fonte de trabalho; depois converter para formato otimizado).
- `assets/textures/`: local para texturas.

## Requisitos

- PS2SDK instalado e configurado.
- Variável de ambiente `PS2SDK` apontando para a instalação.
- Toolchain EE do PS2SDK no `PATH`.

## Compilar

No ambiente PS2SDK, dentro desta pasta:

```sh
make
```

O resultado esperado é `chapolin_arena.elf`. A compilação ainda depende da instalação local do PS2SDK.

## Controles provisórios

- Analógico esquerdo / direcional: movimentação (a implementar no módulo de gameplay).
- X: pulo (a implementar).
- Quadrado: ataque com marreta (a implementar).
- Triângulo: corneta paralisadora (a implementar).
- R1: dash (a implementar).
- L1: evolução (a implementar).

## Próximas entregas técnicas

1. Renderizador 3D e câmera de arena.
2. Modelo do Chapolin com esqueleto e animações.
3. Combate, colisões, vida e energia.
4. Efeitos por evolução: roxo, vermelho e dourado.
5. Arenas, menus, seleção de lutadores e áudio.

### Regra visual das evoluções

- Básica: uniforme vermelho/amarelo e efeitos roxos.
- Evolução 2: uniforme vermelho/amarelo e efeitos vermelhos.
- Evolução 3: corpo dourado, emblema/escudo do peito vermelho e efeitos dourados.
