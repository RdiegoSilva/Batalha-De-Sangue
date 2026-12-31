# Chapolin Arena PS2 - pacote atualizado

## O que foi alterado
- Estrutura organizada em `src/` e `include/`, conforme o Makefile.
- Proporcoes compactas estilo arena de luta PS2: corpo reduzido e cabeca ligeiramente ampliada, sem alterar a posicao dos pes no chao.
- Makefile com verificacao de `PS2SDK` e inclusoes pelo caminho do SDK.
- Workflow do GitHub Actions sem `apt-get` dentro do container PS2DEV.

## Compilar
O ambiente precisa ter PS2SDK e gsKit instalados e as variaveis `PS2DEV`, `PS2SDK` e `GSKIT` configuradas.

```sh
make clean
make
```

O ELF esperado e `chapolin_arena.elf`.

## Observacao
O workflow verifica os caminhos padrao `/usr/local/ps2dev`. Se a imagem `ps2dev/ps2dev` usada no runner tiver o SDK instalado em outro prefixo, a etapa `Verify PS2 toolchain` vai falhar de forma explicita; ajuste as tres variaveis `PS2DEV`, `PS2SDK` e `GSKIT` ao prefixo real da imagem.

A alteracao visual foi aplicada ao renderizador procedural existente. Nao foram adicionados arquivos de modelos externos nem uma malha nova do Chapolin.
