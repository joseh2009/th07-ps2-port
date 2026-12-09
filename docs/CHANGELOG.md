# PS2 port changelog (otim-3)

🇬🇧 English · 🇧🇷 [Português](pt-BR/CHANGELOG.md)

ELF versions delivered while working on the `ps2-otim-3` branch. Nothing here was verified on a console beyond what the "Seen on
console" column says; measurements come from photos of the R3 panel.

| Version | What changed | Seen on console |
|---|---|---|
| v19 to v27 | Audio mixed in its own thread; music read by a thread with non-blocking reads and a start handshake (music was silent because the thread never ran); block cache for the font file (Music Room 13.7 s to 5.1 s); R3 panel in pages (1/3 video, 2/3 audio, 3/3 loading and boot); `th07.dat` kept open between entries; boot stops at the first folder with `th07.dat`; BIOS-style loading bar (removed later) | Yes: no audio crashes, game runs better |
| v28 | Adaptive bullet limit (spread-out skipping instead of every other bullet) | Partly; built without 30 fps and without the L3 menu by mistake |
| v29 to v31 | Skipped the PC vsync probe (88 s of boot); a bar over the logo caused garbage on screen | Yes: visual bug |
| v32 | Skipped the vsync probe keeping `vsyncDisabled = TRUE`; loading bar turned off | Yes: picture normal |
| v33 | GS pipeline (test) | Yes: title without logo and text; marked broken |
| **v34** | v32 plus the bomb clear box shortcut in the bullet update | Yes: FPS 40 to 56 in a bullet scene; `BulletManager::OnUpdate` 10.7 ms to 1.6 to 2.1 ms |
| v35 | Nearest filter (test, `TH07_PS2_NEAREST_FILTER`) | Inconclusive (different scene); dropped |
| v36 to v38 | Customisable pad controls in Key Config plus the button sprites embedded in the ELF (v37 shows them instead of the numbers; v38: transparent background, and a change is two steps: Cross on the row, then the new button) (`TH07_PS2_FIXED_PAD` restores the old fixed layout, `TH07_PS2_NO_PAD_LEGEND` drops the sprites) | Yes: works (v38); v39: direction rows show the d-pad and stick icons, icons moved down 9 px; v41: the Key Config icons are always freed when the menu closes (a grey credits screen was seen after opening Key Config, not confirmed as the cause); v42: code-review fixes (Key Config Reset restores the PS2 defaults, a swap can no longer leave shoot/bomb/pause unassigned, moving the cursor cancels a pending change, stale pad state cleared, one file-read leak) |
| v43 | The original start-up logo (th07logo.jpg) is shown again after the file-check screen, without the refresh-rate probe (`TH07_PS2_NO_LOGO` removes it) | Not yet tested on console |

Recommended stable version: **v34** (v38 adds the customisable controls and was confirmed on console).
