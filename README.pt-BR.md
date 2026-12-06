# Touhou 7 (Perfect Cherry Blossom) para PlayStation 2

🇬🇧 [English version (principal)](README.md) · 🇧🇷 Português

Port experimental de 東方妖々夢 ～ Perfect Cherry Blossom 1.00b para o PlayStation 2, feito em cima da decompilação portável
[`some100/th07`](https://github.com/some100/th07) (SDL2) com ps2dev, ps2sdk e gsKit. A lógica do jogo não é alterada:
movimento, colisão, RNG, replay e padrões ficam como no original. Só mudam o desenho, os buffers, o áudio e a sincronização.

**Este repositório não contém dados do jogo** (`th07.dat`, `thbgm.dat`, `msgothic.ttc`). Você precisa da sua própria cópia legítima.
Os arquivos `*.dat` e `msgothic.ttc` estão no `.gitignore`.

## Estado atual

Testado em um PS2 real (fotos da TV e do painel de diagnóstico R3). Resumo e medições: [docs/pt-BR/ESTADO_ATUAL.md](docs/pt-BR/ESTADO_ATUAL.md).

- Versão estável recomendada: a **v34** (30 fps, menu L3, boot curto, balas mais leves). Os comandos para compilar estão abaixo.
- Várias opções ainda não foram rodadas no console; a tabela de opções em inglês diz o status de cada uma:
  [README-PS2.md](README-PS2.md).

## Como compilar

Precisa do toolchain ps2dev (com SDL2, SDL2_ttf, SDL2_image, freetype, libpng, libjpeg e zlib das ps2sdk-ports).

    export PS2DEV=/usr/local/ps2dev PS2SDK=$PS2DEV/ps2sdk GSKIT=$PS2DEV/gsKit
    export PATH=$PATH:$PS2DEV/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PS2DEV/dvp/bin:$PS2SDK/bin

    # plain: a versão para jogar
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU"

    # profile: igual à plain, mais as páginas do painel R3 (medição)
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU TH07_PS2_AUDIO_PROFILE"

Regras: rode sempre `clean` antes (o Makefile não rastreia dependências de cabeçalhos) e **não** use `TECHDEMO=1` em build com menu
(ele inicia direto na demonstração). Coloque o `th07.elf` ao lado dos seus dados do jogo e rode.

## Estrutura do repositório

| Pasta / arquivo | Conteúdo |
|---|---|
| `src/` | Código do jogo; arquivos do PS2: `graphics/PS2GS.*` (backend da GS), `ps2audio.*`, `ps2boot.cpp`, `Ps2*.hpp` |
| `Makefile.ps2` | Build do PS2 (a opção `DEFS` liga as chaves `TH07_PS2_*`) |
| `README-PS2.md` | Tabela de opções `TH07_PS2_*` (em inglês), limitações e créditos |
| `docs/` | Documentação em inglês (principal); `docs/pt-BR/` tem a versão em português: estado atual, changelog, tutorial, referências, histórico |
| `tools/` | Testes de host (compilam no PC) e scripts de build A/B |
| `experimentos/` | Arquivo histórico: pacotes, patches, logs e comparativos da fase `otim-2` |
| `CMakeLists.txt` | Build portável original (SDL2/OpenGL ES) |

## Branches

- `main`: código mais recente do port PS2 e a documentação.
- `ps2-otim-3`: histórico de trabalho da versão atual (a mesma árvore de código que `main`).
- `ps2-otim-2`, `ps2-port`, `pacote-final`: marcos antigos, mantidos para consulta.

## Créditos

Todo o trabalho de decompilação é de outras pessoas; veja a lista completa em [docs/pt-BR/REFERENCIAS.md](docs/pt-BR/REFERENCIAS.md) e
em [README-PS2.md](README-PS2.md): `some100/th07`, `N0zoM1z0/th07`, GensokyoClub (th06, th08), ps2dev e os ports de th06 para PS2
(`sammwyy/th06-ps2`, `makmal0962/th06-ps2`). Touhou Project é de ZUN (Team Shanghai Alice).

## Sobre o README original

A decompilação portável original (SDL2/OpenGL ES) tem este aviso: no texto antigo, a ordem de bytes big endian não é suportada,
o texto aparece maior que o original e alguns recursos (cor de 16 bits, saída MIDI) não existem. No PS2 a cor é de 16 bits
por padrão e a saída MIDI não é usada. Veja o histórico do git para o texto completo do README antigo.
