<!-- Stage20 Fix-All Task Tracker — 2026-12-02 -->
[x] T1  — Fingerprint must not block on metadata — [FP:IDENT] ok=1 within 2s; lazy meta thread logs [FP:META]
[x] T2  — ready gate: log operands, remove metadata_ok/FOV/brain — [READY] chain/camera/proj_ok/entities/gate logged every 500ms
[x] T3  — Class validation at every chain hop — [HOP] logged at every hop; _gameModel resolved by field name
[x] T4  — Item ESP, no rarity filters — per-family chains + DOUBLE reads; rarity 2-hop; [LOOT:COUNT]
[x] T5  — Neck as a hitbox — joint 3=m_neck_jnt label fixed; doll visual slot 1; [JOINTS] log
[x] T6  — Doll size and background — no black rect; ImGui::Image; kDollCanvasHeight=220 in header
[x] T7  — Vertical compaction — ItemSpacing.y=2, FramePadding.y=3, WindowPadding.y=6
[x] T8  — Accents / UTF-8 — kLatinRanges 0x0020-0x017F for all fonts
[x] T9  — Reorganize aim panel — SeparatorText groups: Ativacao/Mira/Filtros/Hitboxes
[x] T10 — No recoil, read-only — probe 5 shots; [RECOIL:PROBE]; auto-disable if no motion
[x] T11 — No spread, read-only — spread chain char_private+0x10→priv_ctrl+0x2D8→private_spread+0x220
[x] T12 — Roulette, read-only prediction — scaffolding; class scan; [ROULETTE]; offsets TBD from recon
[x] T13 — Build — BrasaCheats_RobRun_Stage20_fix_all.exe — PASS
[x] T14 — live_state.h: add offsets_stale field — struct + size assert updated
[x] T15 — T2: Invert cam priority (Study2 primary, BattleModel optional) + sig probe fix — [CAM:SRC] chosen=state
[x] T16 — T3: Decouple G1/prepare_draw_camera from actor frame cam — G1=PASS with study2
[x] T17 — T4: Degraded publish (state!=1 but camera valid) — ready=1 entities>0
[x] T18 — T5: Fix state machine dead code (0||2 → state 3) + [STATE] logging — state reaches 1
[x] T19 — T6: Banner lifecycle (degraded_ok, 2s hysteresis, 8s hard cap) — banner gone within 2s
[x] T20 — Build + verify SHA differs from 892A9B90 — new SHA=B00C9707... (differs from 892A9B90)
[ ] T21 — Full run: 3 transitions, gates pass, [WRITES] n=0

## Handoff Stage20 — FOV e publisher (2026-12-02)
[!] T1 — Desacoplar publisher de proj_ok — Log atual mostra tick_us avançando e age_ms de 2–20, mas só com proj_ok=y; o caso proj_ok=n não foi observado.
[!] T2 — Matrizes nativas do jogo como projeção primária — Não há evidência de matriz nativa primária nem de proj_ok=y com fov=0.000.
[~] T3 — Corrigir FOV por fontes 0x168, 0x170, 0xB8 e matriz — Log passou de 60.000/source=3 para 61.918/source=1 e G2=PASS após transição; falta confirmar as fontes e a resposta ao aim.
[x] T4 — Calcular delta temporal câmera/entidade — Log registra camera_entity_delta_ms positivo (ex.: 1.351 ms) junto dos QPCs de câmera e actor.
[!] T5 — Separar gate de câmera da projeção e corrigir banner — Stage21 recebeu a correção por geração/FOV; falta executar. A sessão atual ainda alterna o banner.
[!] T6 — Validar projeção e desenho — Após a transição G2–G4 passaram, mas boxes_enabled=0/boxes_drawn=0; falta teste de ossos, veículo, erro de projeção e duas transições.
[!] T7 — Rodada completa — Não executada; o driver foi bloqueado no cliente (NtLoadDriver=0xC0000428, mapper=0xC0000022) e a overlay atual permanece aberta conforme solicitado.
[ ] T8 — Design Stage19 e acentos PT-BR — Aceite: janela/tema iguais ao Stage19, fonte com glifos latinos e nenhum texto mojibake.
