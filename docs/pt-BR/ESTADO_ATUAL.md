# Estado atual do port PS2 (v34)

🇬🇧 [English](../CURRENT_STATE.md) · 🇧🇷 Português

Este documento resume o que está funcionando, o que foi medido e o que está em aberto. As medições vêm de fotos do painel R3 num PS2
real. A tabela completa de opções `TH07_PS2_*` (em inglês) está em [../../README-PS2.md](../../README-PS2.md).

## O que a v34 tem

- Apresentação a 30 fps (`TH07_PS2_FRAMESKIP=1`; a lógica continua a 60 ticks por segundo).
- Menu de desenvolvedor no L3 (`TH07_PS2_DEVMENU`): seletor de fase, god mode, vidas, bombas e poder. Só para testes.
- Painel de diagnóstico no R3 (builds *profile*): páginas 1/3 vídeo e sistema, 2/3 áudio e música, 3/3 carregamento e boot.
- Áudio em thread própria acima da prioridade da principal; música lida por uma thread com leitura antecipada.
- Boot curto: o teste de refresh do monitor (`CheckVSync`, feito para PC) foi pulado.
- Cálculo das balas sem percorrer as 96 caixas de bomba quando nenhuma está ativa.
- Sem barra de loading (`TH07_PS2_LOAD_SCREEN` a traz de volta).

## Plain e profile

- **plain**: para jogar. Só tem o menu L3 (e o contador de fps no painel, se ligado).
- **profile**: igual, mais as páginas de medição do R3 e os contadores por função. O painel custa uns 5 a 6 ms por frame,
  então meça o FPS real na plain.

## Medições (painel R3)

| Assunto | Antes | Depois | Observação |
|---|---|---|---|
| Boot | 101 s até o registro (88 s no teste de vsync) | cerca de uma dezena de segundos (estimativa) | O usuário confirmou que o carregamento "não demora quase nada" |
| `BulletManager::OnUpdate` | 10,7 ms | 1,6 a 2,1 ms | Cenas diferentes, mas a diferença é grande demais para ser a cena |
| FPS numa cena de balas (flores de cerejeira) | 40 | 56 | Painel R3 aberto nas duas |
| GS em spellcard | | 20 a 25 ms | Vira o gargalo: o processador espera a GS |

## Causa do bug visual das versões v29 a v31

O teste de vsync, quando falhava, deixava `vsyncDisabled = TRUE` ("forçar 60 quadros"), e `GameWindow::Render` passa a controlar o
ritmo com um cronômetro de 60 Hz. Pular o teste sem esse valor mudava o caminho de ritmo do jogo e bagunçava o desenho. A v32 liga o
valor direto.

## Opções testadas e descartadas

- `TH07_PS2_GS_PIPELINE`: o EE monta o próximo frame enquanto a GS desenha o atual. No console, o título saiu sem logo e sem texto
  do menu. Parece ser alguma textura reescrita a cada frame e lida antes da GS terminar. Não usar.
- `TH07_PS2_NEAREST_FILTER`: a foto era de outra cena, então não deu para comparar. Descartado.
- Barra de loading sobre a imagem do jogo: duas imagens diferentes nos dois buffers causaram piscar e lixo gráfico.

## Em aberto

- Slow em spellcards pesadas (GS de 20 a 25 ms): ideias não implementadas, em ordem: desenho em pedaços para sobrepor EE e GS com
  proteção de texturas; corte inteligente de balas (enfeites primeiro, balas longe do jogador depois, guiado pelo tempo da GS).
- Comparação independente (revisão por outra pessoa) do conjunto de mudanças.
- Título e menu ainda custam cerca de 18 ms de desenho por frame (parte é o painel R3).

## Regra de dados

`th07.dat` e os outros dados do jogo nunca vão para o GitHub. O `.gitignore` bloqueia `*.dat` e `msgothic.ttc`.
