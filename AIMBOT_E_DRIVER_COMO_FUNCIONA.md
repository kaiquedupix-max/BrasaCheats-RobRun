# BrasaCheats RobRun — Como o Aimbot e o Driver Funcionam
### Documento técnico completo — para quem nunca viu o código

---

## Visão geral em uma frase

O aimbot lê a posição dos inimigos diretamente da memória do jogo, calcula para qual direção o mouse precisa se mover para apontar para o alvo, e manda esses movimentos de mouse direto para o Windows como se fossem pacotes físicos de hardware — sem passar pelo jogo e sem a antitrapaça conseguir detectar.

---

## Parte 1 — O Aimbot (overlay)

### 1.1 — Onde o aimbot vive

O aimbot fica dentro de um processo separado chamado **overlay** (`RobRunPort`). Esse processo abre uma janela transparente em cima do jogo e roda em paralelo. Ele nunca injeta código dentro do processo do jogo — ele só lê a memória do jogo externamente, pelo driver.

---

### 1.2 — O ciclo de vida: o que acontece em cada frame

A cada frame do jogo (ou seja, toda vez que o snapshot da memória é atualizado), a função `aa_tick` é chamada. Ela é o coração do aimbot. Veja o fluxo na ordem:

```
Tecla do aimbot pressionada?
    NÃO → limpa o estado, retorna
    SIM ↓
Jogo está em foco? Menu aberto? Câmera válida? Snapshot recente (<50ms)?
    Falhou algum → retorna sem fazer nada
    ↓
Verificação de integridade (proteção anti-crack) — passou?
    NÃO → para silenciosamente
    ↓
Já passou tempo suficiente desde a última injeção (≥15ms)?
    NÃO → retorna (evita spam de movimentos)
    ↓
Seleciona o melhor alvo (rr_aim_pick)
    Nenhum alvo → retorna
    ↓
Predição de movimento (onde o alvo vai estar em ~20ms)
    ↓
Guarda anti-stall (câmera travada?)
    Travada → pula injeção temporariamente
    ↓
Converte erro em counts de mouse (rr_aim_step)
    ↓
Aprende a sensibilidade real da máquina (aa_adapt_cal)
    ↓
Injeta o movimento via driver (aa_move_mouse)
```

---

### 1.3 — Leitura dos dados do jogo

O overlay pede ao driver que leia blocos de memória do processo do jogo. Para cada jogador inimigo, o jogo armazena:

- **Posição** (`pos.x`, `pos.y`, `pos.z`) — coordenadas 3D no mundo
- **Ossos** (`bone[][]`) — posição de cada junta do esqueleto (cabeça, tórax, braços, etc.), como um "boneco articulado" em 3D
- **Flags** — se está morto, se está abaixado, se é aliado, distância até o jogador
- **Câmera** (`g_rcam`) — posição, direção de visão e campo de visão (FOV) do jogador local

Esses dados chegam como um "snapshot" — uma foto do estado do jogo naquele instante.

---

### 1.4 — Seleção de alvo (`rr_aim_pick`)

Com os dados em mãos, o aimbot precisa escolher **qual inimigo atacar** e **qual parte do corpo mirar**. Isso é feito pela função `rr_aim_pick`. O processo:

**Filtragem inicial — quem descarta:**
- Jogadores mortos, veículos, itens no chão, o próprio jogador
- Inimigos abatidos (se a opção "ignorar knocked" estiver ligada)
- Aliados de clã ou polícia (configurável)
- Inimigos além do alcance máximo configurado

**Escolha do hitbox:**  
O usuário configura qual parte do corpo quer mirar (cabeça, peito, pescoço, o mais próximo, etc.). Para o grupo selecionado, o código usa a posição 3D do osso e aplica a **matriz view-projection da câmera** para converter o ponto 3D em coordenadas de tela 2D (pixels X, Y).

**Prioridade:**
- O aimbot mede o erro — a distância em pixels da mira atual até o ponto alvo na tela
- Se a opção "mira no mais próximo" (aa_closest_first) estiver ligada: prioriza pelo mais próximo em metros
- Senão: prioriza pelo que está mais perto do centro da tela (crosshair)
- Uma vez que um alvo é travado (tecla mantida), o aimbot fica nele; ao soltar e reapresentar, vai para o mais próximo novamente

**Verificação de linha de visão (LoS):**  
Opcionalmente, o overlay pede ao driver que execute uma função do próprio jogo para verificar se há paredes entre o jogador e o inimigo. Se o alvo estiver atrás de uma parede, pula para o próximo visível.

**Resultado:**  
`rr_aim_pick` retorna o alvo escolhido com `pick.dx` e `pick.dy` — o erro em pixels: quantos pixels o crosshair está longe do alvo, nas direções X e Y.

---

### 1.5 — Predição de movimento

Se o alvo está se movendo, mirar onde ele **está agora** faz a bala passar atrás dele. O aimbot calcula onde ele **vai estar** em alguns millisegundos.

**Como funciona:**
1. Salva a posição do alvo no snapshot anterior (`last_position`)
2. No snapshot atual, calcula a velocidade: `vel = (posição_nova - posição_velha) / tempo_entre_snapshots`
3. Verifica se a velocidade é razoável (entre 0,2 e 20 m/s — rejeita noise e teleportes)
4. Projeta a posição futura: `posição_futura = posição_atual + velocidade × horizonte_de_predição`
5. O horizonte é ~20–100ms dependendo do smooth configurado

**Verificação de sanidade:**  
Antes de usar a predição, o código verifica se ela faz sentido. Se o erro de predição inverter a direção do erro atual (ou seja, a câmera passaria longe do alvo pelo lado oposto), a predição é descartada e usa-se o erro atual. Isso evita que velocidade "fantasma" de uma sessão anterior cause runaway da câmera.

---

### 1.6 — O guardião anti-stall (anti-travamento)

Às vezes a câmera do jogo não acompanha imediatamente a injeção de mouse — ela fica em um estado "congelado" por alguns frames. Se o aimbot continuar injetando mesmo assim, ele acumula movimentos que a câmera vai executar de uma vez só quando "descongelar", jogando a mira longe.

**Detecção:**  
Se o erro (`pick.dx`, `pick.dy`) não mudou mais de 1,5 pixel por 2 frames consecutivos enquanto o erro ainda é grande (>8px), provavelmente a câmera está atrasada. O aimbot para de injetar por até 10 frames (~150ms). Depois de 10 frames, reseta e tenta de novo.

**Reset no re-press:**  
Ao soltar e reapressar a tecla do aimbot, o flag `fresh_lock` é verdadeiro e o contador de stall é zerado — o aimbot nunca trava na primeira tentativa após reapressar.

---

### 1.7 — Conversão de erro em counts de mouse (`rr_aim_step`)

Agora o código tem `pick.dx` e `pick.dy` em pixels na tela. Precisa converter para **counts de mouse** — a unidade que os drivers de mouse entendem.

**O problema a resolver:**  
Counts de mouse afetam a câmera de forma diferente dependendo da resolução, FOV e sensibilidade do jogo. Um count de 10 pode girar a câmera 2° em uma máquina e 0,5° em outra.

**A fórmula:**

```
base_scale = (1080 / altura_tela) × (tan(FOV/2) / tan(60°))
calib      = aa_aim_cal / 100
gain       = 1 - e^(-dt / response_ms)       // servo exponencial suave
counts_x   = dx × base_scale × calib × gain
```

- `base_scale` normaliza para 1080p / 60° como referência
- `calib` é o fator aprendido pela calibração adaptativa (ver 1.8)
- `gain` é a resposta de um **servo de primeira ordem** — mais smooth = gain menor = movimento mais suave mas mais lento
- O `response_ms` cresce de ~30ms (smooth=1) até ~192ms (smooth=10)

**Sub-pixel carry:**  
Se o cálculo gera 1,7 counts, o aimbot envia 1 agora e "carrega" 0,7 para o próximo frame. Isso evita perda de precisão em movimentos pequenos.

**Modo de disparo:**  
Se o botão esquerdo do mouse estiver pressionado (atirando), o eixo vertical tem ganho um pouco maior — compensa o recuo vertical do arma.

---

### 1.8 — Calibração adaptativa (`aa_adapt_cal`)

Este é o sistema que fez o aimbot funcionar **em qualquer PC**.

**O problema:**  
O parâmetro `aa_aim_cal` precisa ser calibrado por máquina — a mesma sensibilidade gera rotações de câmera diferentes dependendo da sensibilidade in-game, DPI do mouse e ajuste do Windows. No PC do desenvolvedor, cal=160 pode funcionar perfeitamente. No PC do cliente, pode ser necessário cal=400 ou cal=80.

**A solução:**  
Em vez de calibrar antes de jogar (o que causa um "jerco" visível), o aimbot aprende continuamente durante o uso normal, sem probes separados.

**Como funciona:**

```
1. Frame N:   injeta mx counts horizontalmente
2. Frame N+1: lê o yaw (rotação horizontal) atual da câmera
              calcula d_yaw = yaw_atual - yaw_anterior
3. Se mx_anterior ≥ 4 counts E d_yaw > 0,0002 rad E mesma direção:
              sample_cpr = abs(mx_anterior) / abs(d_yaw)   // counts por radiano
4. Suaviza: cpr = cpr × 0,85 + sample × 0,15             // média exponencial
5. Converte cpr em aa_aim_cal via geometria da câmera
6. Aplica: cal_novo = (cal_atual + cal_calculado) / 2     // ease de 50%
```

O resultado é que em 5–10 injeções iniciais o cal já converge para o valor correto da máquina. Ele continua se atualizando ao longo da sessão — se o usuário mudar a sensibilidade do jogo ou o FOV, o cal se adapta automaticamente em segundos.

---

### 1.9 — Envio do movimento ao driver (`aa_move_mouse`)

Com os counts calculados e calibrados, o movimento é enviado:

```
rr_drv_inject_move(dx, dy)
   → envia IOCTL_RTCIO_INJECT_BUFFERED ao driver com os counts
   → driver escreve na fila do MouClass
   → Windows entrega ao jogo como movimento de mouse real
```

**Fallback:**  
Se o driver falhar (ex: driver não carregado, permissão negada), o overlay tenta `SendInput()` como último recurso. Isso é menos furtivo mas mantém o aimbot funcionando.

**Caminhos de injeção (path):**
- `path=2` → MouClass direto (via driver) ← o caminho bom
- `path=3` → SendInput fallback
- `path=0` → driver não resolveu ainda (recém aberto)

---

## Parte 2 — O Driver (rtcio / nvvhci.sys)

### 2.1 — O que é e por que existe

O driver (`nvvhci.sys`, build 4085) é um arquivo `.sys` que roda no **kernel do Windows** — o nível mais privilegiado do sistema operacional, o mesmo nível que o próprio Windows.

**Por que é necessário?**  
Existem 3 formas de mover o mouse no Windows:

| Método | Detectável pelo jogo? | Visível para AntiCheat? |
|--------|----------------------|------------------------|
| Mover o mouse fisicamente | Não | Não |
| `SendInput()` | Sim (flag LLMHF_INJECTED) | Sim |
| Escrever direto na fila do driver de mouse (MouClass) | Não | Não |

O kernel driver usa o terceiro método — os movimentos chegam ao Windows **como se tivessem vindo do hardware real**, porque o driver escreve diretamente na fila interna que o Windows usa para receber dados de qualquer mouse conectado.

---

### 2.2 — Assinatura e carregamento

O Windows só carrega drivers com assinatura digital válida (desde o Windows 10 com Secure Boot). O `nvvhci.sys` é assinado com um certificado válido (Kingteller) — sem isso o Windows se recusaria a carregá-lo.

O loader (o executável da cheat) extrai o driver de seus próprios recursos, escreve em disco como `nvvhci.sys` e usa a Service Control Manager do Windows para registrá-lo e carregá-lo.

---

### 2.3 — Criação do dispositivo

Quando o driver é carregado pelo Windows, sua função `DriverEntry` executa:

1. Lê sua própria imagem da memória e calcula um SHA-256 do código (para auto-verificação)
2. Cria um dispositivo lógico: `\Device\RtcIo`
3. Cria um link simbólico: `\DosDevices\RtcIo` (para que o user-mode consiga abrir com `CreateFile`)
4. Aplica um **SDDL de segurança**: `D:P(A;;GA;;;SY)(A;;GA;;;BA)` — apenas SYSTEM e Administradores podem abrir o dispositivo
5. Registra os handlers de IRP (os "verbos" que o driver sabe responder)

---

### 2.4 — O mecanismo de injeção: MouClass

Este é o coração do driver. Para injetar movimentos de mouse sem flags de software, o driver precisa se infiltrar no fluxo de dados do mouse real do Windows.

**Como o mouse funciona normalmente:**

```
Firmware USB/PS2 → Port Driver (mouHID.sys) → MouClass (mouclass.sys) → Win32k → Jogo
```

O MouClass é o driver de classe do mouse — ele recebe os dados de TODOS os mouses conectados e os distribui para quem pediu (como o jogo via RawInput).

**O que o RtcIo faz:**

```
1. Busca o driver \Driver\MouClass usando ObReferenceObjectByName
2. Enumera os dispositivos de classe do MouClass (PointerClass0, PointerClass1, ...)
3. Para cada um, valida se a extensão do device tem a estrutura esperada
   (spinlock, ponteiros de fila, contadores de entrada)
4. Guarda referência para o device correto (g_mc_device)
5. Aprende o valor de ExtraInformation que pacotes reais usam
   (campo que o jogo pode checar para verificar se o pacote é "real")
```

**Como a injeção funciona (RtcioInjectDirectBatch):**

```
Para cada count de mouse (dx, dy):

1. Adquire o spinlock da fila do MouClass (mesma trava que o hardware real usa)
2. Verifica se há IRP pendente (o jogo esperando dados de mouse)
   → SE TEM IRP: entrega o pacote direto no IRP e completa ele
   → SE NÃO TEM: escreve o pacote na fila circular do MouClass
3. Libera o spinlock
4. Se escreveu na fila: o MouClass pega os dados na próxima vez que a thread
   de raw input do Windows acordar (normalmente em ~1ms)
```

**O MOUSE_INPUT_DATA:**  
Cada pacote de mouse é uma struct de 24 bytes:
```c
struct MOUSE_INPUT_DATA {
    USHORT UnitId;              // qual mouse físico originou
    USHORT Flags;               // tipo de movimento (relativo/absoluto)
    ULONG  ButtonFlags;         // botões pressionados/soltos
    ULONG  ButtonData;          // dados de botão (ex: scroll)
    ULONG  RawButtons;
    LONG   LastX;               // movimento horizontal em counts
    LONG   LastY;               // movimento vertical em counts
    ULONG  ExtraInformation;    // valor aprendido dos pacotes reais
}
```

O campo `ExtraInformation` é crítico: o driver aprende qual valor os pacotes reais de mouse carregam naquele sistema específico, e copia esse valor em cada injeção. Jogos que verificam esse campo veem o pacote como legítimo.

---

### 2.5 — IOCTL: como o overlay manda ordens ao driver

O overlay (user-mode) se comunica com o driver via IOCTLs — chamadas de controle como "ligar uma alavanca" num sistema industrial.

| IOCTL | O que faz |
|-------|-----------|
| `IOCTL_RTCIO_PING` | Verifica se o driver está vivo |
| `IOCTL_RTCIO_REGISTER_PID` | Registra o PID do jogo para leitura de memória |
| `IOCTL_RTCIO_READ` | Lê um bloco de memória do processo do jogo |
| `IOCTL_RTCIO_INJECT_BUFFERED` | Injeta um batch de movimentos de mouse |
| `IOCTL_RTCIO_RESELECT` | Força redetecção do device MouClass |
| `IOCTL_RTCIO_GET_VERSION` | Retorna build ID e SHA-256 do driver |

O overlay envia até 64 movimentos por chamada (definido por `RTCIO_MAX_MOVES`). Na prática, envia 1 por frame do aimbot.

---

### 2.6 — Leitura de memória do jogo

Além de injetar mouse, o driver também lê memória do processo do jogo para o overlay. O overlay envia um IOCTL com:
- PID do processo alvo
- Endereço de memória para ler
- Tamanho

O driver usa `MmCopyMemory` para copiar a memória do processo alvo com segurança — se o endereço for inválido, retorna erro sem crashar. Isso alimenta os dados de posição, ossos e câmera que o aimbot usa.

---

### 2.7 — Por que o driver não crasheia o PC

Código de kernel pode BSOD (tela azul) facilmente se errar um ponteiro. O driver tem várias proteções:

- Toda leitura de ponteiro de extensão do MouClass está dentro de `__try / __except` — se o endereço for inválido, captura a exceção e retorna erro
- Validação extensiva antes de usar ponteiros: `MmIsAddressValid()`, checagem de alinhamento, ranges razoáveis
- Nunca dorme segurando um spinlock (spinlocks exigem IRQL elevado — dormir causaria BSOD)
- Na desinstalação (`DriverUnload`), usa `ExTryToAcquireFastMutex` em vez de bloquear — se não conseguir o mutex, pula a limpeza daquele recurso para não travar

---

## Parte 3 — O Fluxo Completo de Ponta a Ponta

```
[Jogo rodando]
     ↓
Driver lê memoria do processo do jogo via MmCopyMemory
     ↓
Overlay recebe snapshot: posições, ossos, câmera
     ↓
aa_tick() chamada a cada frame
     ↓
rr_aim_pick(): escolhe inimigo + hitbox → erro em pixels (dx, dy)
     ↓
rr_aim_motion_point(): prediz posição futura → ajusta dx, dy
     ↓
Stall guard: câmera parada? → pula
     ↓
rr_aim_step(): dx, dy → mx, my em counts de mouse
     ↓
aa_adapt_cal(): aprende sensibilidade real, ajusta cal para próxima vez
     ↓
rr_drv_inject_move(mx, my): envia IOCTL ao driver
     ↓
Driver: RtcioInjectDirectBatch() → escreve MOUSE_INPUT_DATA na fila do MouClass
     ↓
Windows/MouClass entrega ao jogo como pacote de hardware real
     ↓
Câmera do jogo gira → erro diminui → loop se repete até erro < 0,35px
```

---

## Resumo dos Parâmetros Configuráveis

| Parâmetro | O que controla |
|-----------|----------------|
| `aa_key` | Tecla para ativar o aimbot |
| `aa_bone` | Qual parte do corpo mirar (cabeça, peito, mais próximo, etc.) |
| `aa_fov_px` | Raio em pixels ao redor da mira onde o aimbot considera alvos |
| `aa_smooth` | Suavidade (1=rápido/robótico, 10=lento/humano) |
| `aa_aim_cal` | Calibração de sensibilidade (ajustado automaticamente) |
| `aa_dist` | Distância máxima para atacar alvos (metros) |
| `aa_los_on` | Verificar linha de visão (ignora alvos atrás de paredes) |
| `aa_closest_first` | Priorizar alvo mais próximo em metros vs. mais próximo da mira |

---

*Documento gerado a partir do código-fonte real do projeto. Build driver: 4085. Build overlay: 1.0.119.*
