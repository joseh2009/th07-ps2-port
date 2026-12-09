# Changelog do port PS2 (otim-3)

🇬🇧 [English](../CHANGELOG.md) · 🇧🇷 Português

Versões entregues como ELF durante o trabalho no branch `ps2-otim-3`. Nada daqui foi verificado em console além do que a coluna
"Visto no console" diz; as medições vêm das fotos do painel R3.

| Versão | O que mudou | Visto no console |
|---|---|---|
| v19 a v27 | Áudio mixado em thread própria; música lida por thread com leitura não bloqueante e espera de início (a música não tocava porque a thread nunca rodava); cache de blocos para a fonte (Sala de Música de 13,7 s para 5,1 s); painel R3 em páginas (1/3 vídeo, 2/3 áudio, 3/3 carregamento e boot); `th07.dat` aberto entre as entradas; boot para no primeiro diretório com `th07.dat`; barra de loading estilo BIOS (depois removida) | Sim: sem travar o áudio, jogo mais fluido |
| v28 | Balas com limite adaptativo (corte distribuído em vez de uma sim, uma não) | Parcial; build sem 30 fps e sem menu L3 por engano |
| v29 a v31 | Corte do teste de vsync do PC (88 s do boot); barra sobre o logo causou lixo gráfico | Sim: bug visual |
| v32 | Corte do teste de vsync mantendo `vsyncDisabled = TRUE`; barra de loading desligada | Sim: visual normal |
| v33 | GS pipeline (teste) | Sim: título sem logo e sem texto; marcado como quebrado |
| **v34** | v32 mais o atalho das caixas de bomba no cálculo das balas | Sim: FPS de 40 para 56 numa cena de balas; `BulletManager::OnUpdate` de 10,7 ms para 1,6 a 2,1 ms |
| v35 | Filtro nearest (teste, `TH07_PS2_NEAREST_FILTER`) | Inconclusivo (cena diferente); descartado |
| v36 to v38 | Controles do joystick personalizáveis no Key Config e sprites dos botões embutidos no ELF (a v37 os mostra no lugar dos números; v38: fundo transparente, e a troca é em dois passos: X na linha, depois o novo botão) (`TH07_PS2_FIXED_PAD` volta ao layout fixo antigo, `TH07_PS2_NO_PAD_LEGEND` tira a legenda) | Sim: funcionou (v38); v39: as linhas de direção mostram os ícones do direcional e do analógico, ícones 9 px mais abaixo; v41: os ícones do Key Config são sempre liberados ao fechar o menu (tela cinza nos créditos depois de abrir o Key Config, causa não confirmada); v42: correções da revisão de código (o Reset do Key Config volta aos padrões do PS2, uma troca não deixa mais tiro/bomba/pausa sem botão, mover o cursor cancela a troca pendente, estado velho do controle é limpo, um vazamento na leitura de arquivo) |
| v43 | A logo original de início (th07logo.jpg) volta a aparecer depois da tela de conferência de arquivos, sem o teste de taxa de atualização (`TH07_PS2_NO_LOGO` remove) | Ainda não testado no console |

Estável recomendada: **v34** (a v38 inclui os controles personalizáveis e foi confirmada no console).
