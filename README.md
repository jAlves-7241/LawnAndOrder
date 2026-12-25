# Lawn & Order - Controlador de Rega Autónomo (ESP32)

Sistema de rega automática para jardim, baseado em ESP32, com ecrã LCD 2004 (I2C), encoder rotativo, relógio de tempo real (RTC) e controlo de até 4 zonas de rega através de relés. A execução da rega e da interface é orientada por ciclo e não espera pelo fim de uma rega; algumas operações curtas de periféricos, LittleFS e NVS são síncronas. O histórico é guardado em LittleFS, as configurações em NVS Flash, e existe um terminal de comandos via Serial.

Este projeto foi desenvolvido com [PlatformIO](https://platformio.org/) e é compatível com simulação no [Wokwi](https://wokwi.com/).

---

## Funcionalidades Principais

- **4 modos de rega automática**: Intenso, Médio, Fraco e Desativado, cada um com horários predefinidos (configuráveis em `config.h`).
- **Modo Personalizado**: o utilizador define o número de ciclos diários (1–4), a frequência em dias (a cada N dias) e o horário exato de cada ciclo.
- **Rega manual**: rega geral (todas as zonas ativas) ou rega personalizada (seleção de zonas + duração).
- **Gestão de 4 zonas independentes**: nome, ativação e duração (0–20 min) configuráveis por zona.
- **Suspensão temporária**: pausa a rega automática por um número de dias definido pelo utilizador.
- **Assistente de configuração inicial (Setup Wizard)**: guia o utilizador no primeiro arranque (data/hora, modo, zonas).
- **Histórico de regas**: gravado em CSV no LittleFS, com cache em RAM/NVS para acesso instantâneo no LCD e exportação completa via Serial (com timeout de proteção contra bloqueio da porta série).
- **Recuperação de falha de energia**: após reiniciar, um ciclo interrompido é validado contra o RTC, limites de duração, idade máxima, contador de retentativas por zona e próximo horário; o progresso da zona ativa é guardado em NVS a cada `RECOVERY_CHECKPOINT_MIN` (2 min) para limitar repetições em caso de blackout. Ver os limites de segurança abaixo.
- **Hora automática com DST (horário de verão)**: suporte às regras europeias de transição de horário.
- **Terminal de comandos Serial**: consulta de estado, acerto de hora, exportação/importação de configurações e histórico, reset remoto.
- **Tolerância a falhas do RTC**: a interface continua a funcionar com relógio por software, mas a hora é marcada como inválida e a rega automática fica inibida até existir uma hora válida. O RTC é consultado periodicamente (intervalo nominal de 30 s); saltos súbitos superiores a 60 s num relógio já válido exigem confirmação numa segunda leitura (±2 s) para rejeitar corrupções pontuais por EMI, e falhas persistentes despoletam tentativas de deteção e recuperação do barramento I2C (com guarda de inicialização `TwoWire` sob ESP32 Core 3.x).
- **Suporte multi-idioma**: textos do LCD e do terminal Serial separados e configuráveis independentemente (`PT`/`EN`) em `i18n_ui.h` / `i18n_serial.h` (com cabeçalho agregado `i18n.h` e ficheiros dedicados em `src/i18n/`).

## Decisões de projeto e limites operacionais

- **Retoma após blackout e desgaste da flash**: a NVS guarda o início do ciclo, a fila, a posição da zona, os minutos acumulados e o tempo restante da zona ativa em incrementos de `RECOVERY_CHECKPOINT_MIN` (2 min) para limitar escritas na flash. Se faltar energia durante uma zona, ao reiniciar são executados apenas os minutos inteiros em falta (repetindo no máximo até ao intervalo do último checkpoint, <2 min). O contador `retry_count` só é limpo quando a zona conclui, limitando qualquer zona em falha periódica a `MAX_RECOVERY_RETRIES` (3) tentativas. Em retomas `AUTO`, zonas desativadas (ou com duração 0 min) na configuração atual são ignoradas; se não restarem zonas elegíveis ou se uma retoma válida for abortada (limite de tentativas, expiração, suspensão ou ausência de RTC no arranque), os minutos já regados antes da falha são registados no histórico antes de limpar o estado. A retoma só ocorre se houver hora válida (com RTC de hardware presente) e as verificações de duração e intervalo de segurança permitirem. Para instalações em que qualquer repetição adicional não seja aceitável, usar um corte de água independente ou exigir confirmação manual após um blackout.
- **Redundância de configuração em NVS**: as definições são gravadas em dois slots alternados (`cfg` / `cfg_b`) com contador de sequência e CRC-16/CCITT (mantendo retrocompatibilidade de leitura com `cfg` sem envelope v6). Se o slot mais recente estiver corrompido ou apenas um slot existir, o arranque recupera o backup válido e agenda a reparação do espelho em segundo plano (sem bloquear a persistência de `sched_tr`); se ambos falharem (corrupção ou incompatibilidade de versão), o sistema reverte em segurança para `DESATIVADO`, regista erro (`LOG_E`), apresenta um alerta persistente no LCD antes do assistente inicial e sinaliza o estado no comando `status`. Falhas de escrita em NVS usam backoff exponencial (`5 s → 30 s → 5 min → 30 min`) para evitar desgaste da flash e spam de logs, sinalizando falhas persistentes em `status`. A arquitetura inclui ainda um hook de migração `N-1` para futuras evoluções de esquema.
- **Proteção contra preempção e colisões de agendamento**: regas manuais e testes recusam interromper um ciclo já em curso (defesa no controlador e aviso no LCD `"Rega em curso / Pare a rega primeiro"`). No modo `PERSONALIZADO`, o espaçamento mínimo entre ciclos inclui margem de comutação/dead-time mesmo com uma única zona ativa (mínimo `+1 min` para 1 zona) para evitar colisões diárias. Se um horário automático coincidir com um teste (`TEST`) ou rega personalizada (`CUSTOM`), o agendamento é adiado e recuperado automaticamente mal o ciclo termine (dentro de `SCHED_CATCHUP_WINDOW_S`, 30 min); se coincidir com uma rega geral manual (`MANUAL`) ou exceder a janela de recuperação, o horário é marcado sem duplicação (incluindo bloqueio da 2.ª passagem no recuo DST) e um aviso `Ignorada HH:MM` é apresentado no ecrã inicial e em `status`.
- **Hora de verão**: a proteção contra a hora repetida no fim do DST (`DST_DUP_WINDOW_S` = 2 h) persiste os marcadores de último disparo em NVS (`sched_tr`, com CRC-16) para evitar ativações duplicadas mesmo após reinício dentro da janela de recuo. Alterações de modo ou edições de horários preservam marcadores de slots com o mesmo `(hora, minuto)` e marcam slots recém-decorridos dentro de `SCHED_CATCHUP_WINDOW_S`; apenas acertos manuais de relógio (`manualRevision()`) limpam integralmente `sched_tr`.
- **RTC indisponível**: no assistente inicial, é possível confirmar que se pretende continuar sem RTC. A interface e a rega manual continuam disponíveis. Sem uma hora válida, rega agendada, suspensões temporizadas e validação da retoma após blackout ficam inibidas. No LCD, falhas de escrita no DS3231 não ativam silenciosamente o relógio por software; apenas `set_time` por Serial pode acertar o relógio por software e permitir automatismos até ao próximo reboot. Para operação automática persistente, defina/recupere o RTC.
- **Histórico**: o arranque tenta montar LittleFS sem formatação (`begin(false)`, com retentativa) e consulta a cache NVS (`hblob`, com CRC-16 e verificação de tamanho). Se houver histórico conhecido em NVS, a formatação automática destrutiva é inibida para preservar os dados; registos adiados durante rotação são persistidos em `/hist_pend.txt` e reprocessados em ordem FIFO (tanto no arranque como durante backoff de rotação), com falha segura em erros de `seek()`/leitura para evitar duplicações. A exportação via Serial cancela automaticamente após `EXPORT_STALL_TIMEOUT_MS` (15 s) se o buffer TX ficar bloqueado, garantindo que o relógio RTC, os logs e a fila de registos nunca ficam paralisados. As configurações NVS são armazenadas separadamente; exporte o histórico para cópia duradoura.
- **Saída de relé**: o firmware comanda os GPIOs para o estado OFF no arranque, mas não consegue detetar um relé ou válvula mecanicamente preso. A instalação deve usar alimentação, isolamento e válvulas adequados; para instalações onde uma fuga tenha consequências relevantes, considere um corte de água independente.

A simulação Wokwi usa o modelo RTC disponível no simulador e não reproduz todas as características elétricas e de falha do DS3231 físico. A validação em hardware com o DS3231 é a referência para o comportamento real.

---

## Hardware Necessário

| Componente | Notas |
|---|---|
| ESP32 DevKit C (v4) | Microcontrolador principal |
| LCD 2004 com módulo I2C | 20 colunas × 4 linhas, endereço `0x27` |
| Módulo RTC DS3231 | Relógio de tempo real com bateria (o Wokwi usa o modelo RTC disponível no simulador) |
| Encoder rotativo KY-040 | Navegação nos menus (rotação + clique) |
| Módulo de relés (até 4 canais) | Controlo das eletroválvulas, ativo em LOW por defeito |

### Mapa de Pinagem (ver `src/config.h`)

| Função | Pino |
|---|---|
| I2C SDA / SCL (LCD + RTC) | GPIO 21 / GPIO 22 |
| Encoder CLK / DT / SW | GPIO 32 / GPIO 33 / GPIO 25 |
| Relé Zona 1 / 2 / 3 / 4 | GPIO 26 / 27 / 18 / 19 |

> O ficheiro `diagram.json` contém o esquema de ligações pronto a usar no simulador Wokwi (incluindo 4 LEDs indicadores ativos em LOW para as zonas Z1–Z4).
>
> **Atenção (hardware real):** Os GPIOs do ESP32 operam a **3,3 V** e não são tolerantes a 5 V. Ao ligar um LCD 2004 ou módulo RTC alimentado a 5 V com resistências de pull-up a 5 V no barramento I2C (`SDA`/`SCL`), utilize um conversor bidirecional de níveis lógicos (3,3 V ↔ 5 V) ou alimente o DS3231 a 3,3 V com pull-ups ligados a 3,3 V. Os pinos predefinidos dos relés (GPIO 26, 27, 18 e 19) permanecem em alta impedância no reset de hardware (sem pull-downs internos, sem funções de *strapping* e sem pulsos de boot ROM), evitando ativações espúrias no arranque em bancada; para instalações exteriores ou com cablagem longa/ruidosa, recomenda-se adicionar resistências externas de pull-up de 10 kΩ ao rail lógico e supressão de transientes (díodo flyback em DC ou RC-snubber/MOV em AC) nas bobinas das eletroválvulas.

---

## Estrutura do Projeto

```
.
├── platformio.ini       # Configuração do ambiente PlatformIO (board, libs, build flags)
├── wokwi.toml            # Configuração da simulação Wokwi
├── diagram.json           # Esquema de ligações para o simulador Wokwi
├── .github/workflows/ci.yml # Pipeline CI (testes nativos multi-flag/fuso + builds ESP32)
├── lib/
│   └── LiquidCrystal_I2C/   # Driver LCD I2C vendored com fast-abort e rastreio de erros
├── src/
│   ├── main.cpp            # Ponto de entrada: setup() e loop() principais
│   ├── config.h            # Pinagem, constantes temporais e valores por defeito
│   ├── i18n.h               # Cabeçalho agregado de idiomas (inclui i18n_ui.h e i18n_serial.h)
│   ├── i18n_ui.h            # Seletor de idioma da interface LCD (PT/EN)
│   ├── i18n_serial.h        # Seletor de idioma dos logs e terminal Serial (PT/EN)
│   ├── i18n/                # Tabelas de strings separadas (ui_pt/en.h, serial_pt/en.h)
│   ├── log.h                # Sistema de logs com 4 níveis, filtrado em compile-time
│   ├── AppState.h / .cpp     # Estado central da aplicação (gState)
│   ├── Display.h / .cpp       # Driver LCD com shadow buffering (sem flicker)
│   ├── Encoder.h / .cpp        # Driver do encoder rotativo (interrupções + debounce)
│   ├── RTClock.h / .cpp         # Interface com o RTC, fuso horário e DST automático
│   ├── Scheduler.h / .cpp        # Motor de agendamento automático O(1)
│   ├── WateringController.h / .cpp # Controlo dos relés e da fila de rega
│   ├── History.h / .cpp           # Histórico de regas em CSV (LittleFS)
│   ├── Storage.h / .cpp            # Persistência de configurações em NVS Flash
│   ├── SystemBoot.h / .cpp         # Orquestração partilhada bootSystem()/tickSystem(), relés seguros e recuperação I2C
│   ├── Terminal.h / .cpp            # Terminal de comandos interativo via Serial
│   ├── UI.h / .cpp                   # Gestor de interface e navegação entre ecrãs
│   ├── README.md                      # Documentação detalhada do código fonte e da UI
│   └── ui/                             # Ecrãs da interface (padrão polimórfico)
│       ├── UIScreen.h                   # Classe base abstrata de ecrã
│       ├── UITypes.h                     # MenuID, DurContext, TimeEditContext, SetupStep, ActionKind, MenuAction, ConfirmKind, ConfirmAction
│       ├── MenuBuilder.h / .cpp           # Construção dinâmica de itens de menu
│       ├── ScreenIdle.h / .cpp             # Ecrã principal (idle)
│       ├── ScreenMenu.h / .cpp              # Menus scrolláveis
│       ├── ScreenCommon.h / .cpp             # Ecrãs Info / Confirm / Done
│       ├── ScreenEditors.h / .cpp             # Seletores de duração, data e hora
│       └── ScreenSetup.h / .cpp                # Assistente de configuração inicial
└── test/                                       # Suite de testes nativos Unity e mocks hardware
```

Para uma descrição detalhada de cada módulo, do fluxo de inicialização e do ciclo de execução principal, consulte **[src/README.md](src/README.md)**.

---

## Como Compilar e Carregar

### Pré-requisitos

- [PlatformIO Core](https://platformio.org/install) (CLI) ou a extensão PlatformIO no VS Code.
- Alvo suportado: **ESP-IDF 5.x / Arduino-ESP32 Core 3.x** (resolvido via `espressif32 @ 8.0.0` em `platformio.ini`; verificado em tempo de compilação).

### Compilar

```bash
pio run
```

### Carregar para o ESP32

```bash
pio run -t upload
```

### Monitor Série

```bash
pio device monitor
```

(baud rate: `115200`, configurado em `platformio.ini`)

### Automated Unit Testing

Host-native unit test suite executed via PlatformIO and Unity:

```bash
# Execute fast unit suites (384 tests across 11 suites)
pio test -e native

# Execute longevity soak & wraparound suite last, only if unit tests pass (compiled with -O2, 13 tests)
pio test -e native && pio test -e native_soak

# Measure gcov line/branch/function coverage across native unit suites
rm -rf .pio/build/native && PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov" pio test -e native && python3 test/coverage.py --min-line-pct 85 --min-branch-pct 72 --allow-uncompiled src/main.cpp

# Filter by module (e.g. scheduler, watering, terminal, ui, soak)
pio test -e native -f test_scheduler
pio test -e native_soak
```

For mock layer implementation, technical specifications, and extension guidelines, see **[test/README.md](test/README.md)**.


## Terminal de Comandos (Serial, 115200 baud)

Disponível através de `pio device monitor` ou qualquer terminal série:

| Comando | Descrição |
|---|---|
| `help` / `?` | Mostra a lista de comandos disponíveis |
| `status` | Relatório em tempo real do sistema |
| `set_time AAAA-MM-DD HH:MM:SS` | Define a data e hora local (rejeitado durante rega ativa) |
| `set_zone_name <1-4> <nome>` | Renomeia uma zona em runtime (1–7 carateres ASCII suportados pelo LCD, sem duplicados; gravado em NVS v6; rejeitado durante rega ativa) |
| `export_config` | Exporta a configuração atual como string hexadecimal |
| `import_config <hex>` | Importa configuração v6 a partir de string hexadecimal de 136 carateres com CRC-16 (rejeitada durante rega ativa) |
| `export_history` | Exporta todo o histórico de regas em CSV via Serial |
| `clear_history [force]` | Apaga permanentemente o histórico de regas (pede confirmação; `force`/`--force` formata LittleFS em erro persistente; rejeitado durante rega ativa) |
| `stop` | Aborta imediatamente a rega ativa |
| `reboot` | Reinicia o controlador (desenergiza relés e guarda checkpoint dos minutos completos preservando o estado de retoma; use `stop` primeiro para cancelar uma rega ativa) |
| `i2c_scan` | Executa um scan ao barramento I2C (rejeitado durante rega ativa) |

---

## Configuração e Personalização

A maioria dos parâmetros do sistema está centralizada em **`src/config.h`** e pode ser ajustada antes de compilar, sem necessidade de alterar lógica de código. Os mais relevantes:

| Define | Descrição | Valor por defeito |
|---|---|---|
| `LCD_ADDR` | Endereço I2C do LCD | `0x27` |
| `RELAY_ON` / `RELAY_OFF` | Polaridade do módulo de relés (alterar para `HIGH`/`LOW` se a placa for ativa-HIGH) | `LOW` / `HIGH` |
| `TIMEZONE_OFFSET` | Fuso horário base, em horas | `0` |
| `AUTO_DST_DEFAULT` | Ativa por defeito a compensação automática de horário de verão (regras EU) | `true` |
| `SCHED_INTENSO_*` / `SCHED_MEDIO_*` / `SCHED_FRACO_*` | Horários (hora/minuto) de cada slot dos modos predefinidos | ver `config.h` |
| `SCHED_CUSTOM_*` | Valores iniciais do modo Personalizado (hora do 1º ciclo, intervalo em dias, nº de ciclos) | 06:00 / 1 dia / 1 ciclo |
| `ZONE1_NAME..ZONE4_NAME` / `ZONE1_DUR..ZONE4_DUR` | Nome e duração (min) de fábrica de cada zona (nomes devem ter 1–7 carateres ASCII suportados pelo LCD; alteráveis em runtime com `set_zone_name`) | ver `config.h` |
| `NUM_ZONES` | Número de zonas de rega suportadas (fixo em `4` pelo esquema binário NVS v6, CSV e UI 20×4) | `4` |
| `MAX_SLOTS_PER_MODE` | Número máximo de ciclos diários no modo Personalizado (fixo em `4` pelo esquema NVS v6 e UI 20×4) | `4` |
| `IDLE_TIMEOUT_MS` | Tempo de inatividade até regressar ao ecrã inicial | `30000` (30 s) |
| `BACKLIGHT_TIMEOUT_NEVER` | Valor sentinela para "luz de fundo sempre ligada" (selecionável no menu Definições Avançadas) | `0xFFFFFFFF` |
| `DISPLAY_OFF_DELAY_MS` | Atraso adicional após apagar a luz de fundo até desligar os pixels do LCD | `20000` (20 s) |
| `ZONE_TEST_DURATION_S` | Duração de cada zona no modo de teste manual | `5` s |
| `ZONE_WAIT_DELAY_MS` | Tempo de espera entre o fecho de uma válvula e a abertura da seguinte | `5000` ms |
| `RELAY_DEADTIME_MS` | Dead-time de segurança aplicado antes de ativar um relé | `20` ms |
| `WDT_TIMEOUT_S` | Timeout do watchdog de hardware | `8` s |
| `SUSPEND_DEFAULT_DAYS` | Valor inicial sugerido ao suspender a rega | `3` dias |
| `MAX_RECOVERY_RETRIES` / `RECOVERY_MAX_AGE_S` | Limite de tentativas falhadas de retoma por zona (`3`, repostas apenas ao concluir a zona) e idade máxima absoluta de recuperação (`7200` s / 2 h) | `3` / `7200` |
| `RECOVERY_CHECKPOINT_MIN` | Intervalo (min) para guardar progresso da zona ativa em NVS durante a rega | `2` min |
| `EXPORT_STALL_TIMEOUT_MS` | Timeout (ms) para cancelar automaticamente uma exportação de histórico bloqueada no buffer TX Serial | `15000` (15 s) |
| `POST_WATERING_LCD_RECOVER_MS` | Atraso (ms) após o fim de uma rega para re-inicializar silenciosamente o LCD contra ruído EMI dos relés | `2000` (2 s) |
| `SAFETY_GAP_SEC` | Intervalo mínimo de segurança (s) entre o fim estimado de um ciclo recuperado e o próximo ciclo agendado, para evitar sobreposição (horários personalizados com menos de ~2 h de intervalo não retomam após blackout) | `7200` (2 h) |
| `SCHED_CATCHUP_WINDOW_S` | Janela (s) após o arranque ou salto de hora de verão para recuperar um horário perdido sem repetir ciclos já iniciados | `1800` (30 min) |
| `DATE_YEAR_MIN` / `DATE_YEAR_MAX` | Intervalo de anos aceite no editor de data e no `set_time` | `2020` – `2099` |
| `HISTORY_MAX_ENTRIES` | Número máximo de linhas guardadas no ficheiro de histórico antes de rotação | `1500` |
| `HISTORY_DISPLAY` | Número de entradas de histórico mostradas no menu do LCD | `3` |
| `MENU_WRAP_AROUND` | Se `1`, a navegação nos menus dá a volta ao chegar ao fim da lista | `1` |
| `LOG_LEVEL` | Nível de verbosidade dos logs Serial (`LVL_NONE`..`LVL_DEBUG`) | `LVL_INFO` |
| `NVS_VERSION` (em `Storage.h`) | Versão do esquema NVS v6 (inclui nomes das zonas em `AppConfigBlob`, CRC-16/CCITT em `AppConfigBlob` e cache atómica `hblob`, além de `RecoveryState::retry_count`); incrementar sempre que a estrutura mudar | `6` |

O idioma da interface LCD e dos logs/terminal Serial é definido de forma independente em `platformio.ini`:

```ini
build_flags =
    -D LANG_UI_PT       ; LANG_UI_PT ou LANG_UI_EN
    -D LANG_SERIAL_EN   ; LANG_SERIAL_PT ou LANG_SERIAL_EN
```
