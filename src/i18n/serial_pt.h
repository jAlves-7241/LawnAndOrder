#pragma once

// Etiquetas de formato de log e nomes de componentes
#define TXT_LOG_UPTIME_PREFIX "Ligado"
#define TXT_LOG_LVL_ERROR "ERRO"
#define TXT_LOG_LVL_WARN "AVISO"
#define TXT_LOG_LVL_INFO "INFO"
#define TXT_LOG_LVL_DEBUG "DEPURACAO"

#define TXT_LOG_TAG_SYS "Sistema"
#define TXT_LOG_TAG_STORAGE "Definicoes"
#define TXT_LOG_TAG_CLOCK "Relogio"
#define TXT_LOG_TAG_SCHEDULE "Agendamento"
#define TXT_LOG_TAG_WATER "Rega"
#define TXT_LOG_TAG_HIST "Historico"
#define TXT_LOG_TAG_LCD "Ecra"
#define TXT_LOG_TAG_UI "Interface"
#define TXT_LOG_TAG_TERM "Terminal"
#define TXT_LOG_TAG_I2C "Dispositivos"

#define TXT_SER_YES "Sim"
#define TXT_SER_NO "Nao"
#define TXT_SER_ON "ON"
#define TXT_SER_OFF "OFF"
#define TXT_SER_ENABLED "ativado"
#define TXT_SER_DISABLED "desativado"
#define TXT_SER_TRIG_AUTO "Automatica"
#define TXT_SER_TRIG_MANUAL "Manual"
#define TXT_SER_TRIG_CUSTOM "Personalizada"
#define TXT_SER_TRIG_TEST "Teste"
#define TXT_SER_ZONE_DUR_FMT "%sZona %d: %u min"

// Motivos de reinicio e descricoes de erro
#define TXT_RST_POWERON "Ligacao a corrente"
#define TXT_RST_EXT "Botao de reinicio externo"
#define TXT_RST_SW "Reinicio por software"
#define TXT_RST_PANIC "Falha grave do sistema"
#define TXT_RST_WDT "Reinicio automatico apos bloqueio"
#define TXT_RST_DEEPSLEEP "Saida de suspensao profunda"
#define TXT_RST_BROWNOUT "Queda de tensao eletrica"
#define TXT_RST_OTHER "Outro reinicio (codigo %d)"
#define TXT_ERR_INV_ARG "argumento invalido"
#define TXT_ERR_INV_STATE "estado invalido"
#define TXT_ERR_NO_MEM "memoria insuficiente"
#define TXT_ERR_NOT_FOUND "nao encontrado"
#define TXT_ERR_CODE_FMT "codigo de erro %d"

// Nomes amigaveis de dispositivos I2C
#define TXT_I2C_DEV_LCD "Ecra LCD"
#define TXT_I2C_DEV_RTC "Relogio de Hardware"
#define TXT_I2C_DEV_EEPROM "Memoria do Relogio"
#define TXT_I2C_DEV_UNKNOWN "Dispositivo desconhecido"

#define TXT_LOG_START_EXPORT "A iniciar exportacao do historico..."
#define TXT_LOG_NO_EXPORT_ROT                                                  \
  "Nao e possivel exportar durante a limpeza do historico"
#define TXT_LOG_EXPORT_SUPPRESSED                                              \
  "%u mensagem(ns) ocultada(s) na exportacao (%u aviso/erro)"
#define TXT_LOG_EXPORT_SUPPRESSED_INFO "%u mensagem(ns) ocultada(s) na exportacao"
#define TXT_SYS_STATUS_HDR                                                     \
  "================== ESTADO DO SISTEMA =================="
#define TXT_TERM_STAT_WAIT_ZONE                                                \
  "A aguardar entre zonas (proxima e a Zona %d)\r\n"
#define TXT_TERM_STAT_WATER_PROG "A regar Zona %d - Progresso: %d%%\r\n"
#define TXT_TERM_STAT_FW "  Firmware:    %s (compilado %s)\r\n"
#define TXT_TERM_STAT_UPTIME "  Ligado ha:   %lud %02lu:%02lu:%02lu\r\n"
#define TXT_TERM_STAT_RESET "  Ultimo Arranque: %s\r\n"
#define TXT_TERM_STAT_MEM "  Memoria:     Heap %lu B (min %lu B), Stack min %lu B\r\n"
#define TXT_TERM_STAT_DST "  Hora Verao:  %s\r\n"
#define TXT_TERM_STAT_SCHED_DAILY "  Horarios:    %s (Diaria)\r\n"
#define TXT_TERM_STAT_SCHED_EVERY "  Horarios:    %s (a cada %u dias)\r\n"
#define TXT_TERM_STAT_HIST_OK "  Historico:   %u/%u registos"
#define TXT_TERM_STAT_HIST_LAST " (ultimo: %04u-%02u-%02u %02u:%02u)\r\n"
#define TXT_TERM_STAT_HIST_ERR "  Historico:   AVISO - Armazenamento indisponivel"
#define TXT_TERM_STAT_NVS_PEND "  Definicoes:  AVISO - Alteracoes por guardar (a tentar)"
#define TXT_TERM_STAT_LCD_ERR "  Ecra LCD:    AVISO - Falha de comunicacao detetada"
#define TXT_TERM_STAT_WDT_ERR "  Watchdog:    AVISO - Protecao contra bloqueios inativa"
#define TXT_TERM_STAT_I2C_REC "  Reinicios I2C: %lu\r\n"
#define TXT_TERM_STAT_WATER_DET "A regar Zona %d (%s) [%s %u/%u] - %u%% (faltam %02u:%02u)\r\n"
#define TXT_TERM_STAT_WAIT_DET "A aguardar entre zonas (proxima: Zona %d - %s, %u/%u, %us)\r\n"
#define TXT_LOG_HIST_EXPORT_TIMEOUT "Exportacao do historico bloqueada - cancelada por seguranca"
#define TXT_LOG_NVS_RECOVERED "Definicoes guardadas apos nova tentativa"
#define TXT_LOG_LCD_EMI_RECOVER "Ecra atualizado apos ciclo de rega"
#define TXT_SETUP_DONE_LOG "Configuracao inicial concluida"
#define TXT_LOG_DEFAULTS_LOADED                                                \
  "Predefinicoes carregadas (Modo: %s, Zonas: %d)"
#define TXT_LOG_MEM_CLEARED "Definicoes apagadas (reposicao de fabrica)"
#define TXT_LOG_INT_FOUND_INFO                                                 \
  "Ciclo interrompido (%s, Zona %u) - a verificar retoma"
#define TXT_LOG_RESUME_ZONE "A retomar rega na Zona %u (%s)"
#define TXT_LOG_RTC_INVALID_RESUME "Retoma ignorada: hora do relogio invalida"
#define TXT_LOG_REC_SKIP_CFG "Retoma ignorada: definicoes nao configuradas ou falharam"
#define TXT_LOG_REC_SKIP_DISABLED "Retoma ignorada: rega automatica desativada"
#define TXT_LOG_REC_SKIP_SUSP "Retoma ignorada: rega automatica em pausa"
#define TXT_LOG_REC_SKIP_NVS "Retoma ignorada: falha ao guardar estado de retentativa"
#define TXT_LOG_ZONE_DEACTIVATED_INT "Zona %d (%s) parada cedo apos %u min"
#define TXT_LOG_ZONE_DEACTIVATED_INT_SEC "Zona %d (%s) parada cedo apos %lu s"
#define TXT_LOG_STOP_DURING_WAIT "Parada entre zonas (proxima era a Zona %d - %s)"
#define TXT_LOG_ZONE_DEACTIVATED "Zona %d (%s) concluida (%u min)"
#define TXT_LOG_ZONE_DEACTIVATED_SEC "Zona %d (%s) concluida (%lu s)"
#define TXT_LOG_ZONE_ACTIVE_MIN "Zona %d (%s) ligada por %lu min"
#define TXT_LOG_ZONE_ACTIVE_SEC "Zona %d (%s) ligada por %lu s"
#define TXT_LOG_NEXT_WATERING "Proxima rega automatica: %02d:%02d (Modo: %s)"
#define TXT_LOG_NEXT_WATERING_SUSP                                             \
  "Proxima rega as %02d:%02d (%s), atualmente em pausa"
#define TXT_LOG_NEXT_WATERING_OFF "Rega automatica desativada"
#define TXT_LOG_LCD_READY "Ecra LCD pronto (%dx%d)"
#define TXT_LOG_LCD_INIT_FAIL "Ecra LCD nao respondeu"
#define TXT_LOG_LCD_RECOVERED "Ecra LCD voltou a responder"
#define TXT_LOG_LCD_REC_FAIL "Ecra LCD continua sem resposta apos reiniciar ligacao"
#define TXT_LOG_LCD_COMM_ERR "Ecra LCD falhou 3 vezes - a reiniciar ligacao"
#define TXT_LOG_TERM_READY "Consola serie pronta (digite 'help')"
#define TXT_TERM_WELCOME_HDR "                   LAWN & ORDER - COMANDOS TERMINAL                   "
// Terminal
#define TXT_TERM_ERR_OVERFLOW "\r\nErro: Comando demasiado longo (buffer cheio)."
#define TXT_TERM_CANCELLED "Operacao cancelada."
#define TXT_TERM_UNKNOWN_CMD                                                   \
  "Comando desconhecido: '%s'. Digite 'help' ou '?' para ver a lista de "      \
  "comandos.\r\n"
#define TXT_TERM_HELP_TITLE "Comandos Disponiveis:"
#define TXT_TERM_HELP_1                                                        \
  "  help, ?                      - Mostra este menu de ajuda"
#define TXT_TERM_HELP_2                                                        \
  "  status                       - Relatorio em tempo real do sistema"
#define TXT_TERM_HELP_3                                                        \
  "  set_time AAAA-MM-DD HH:MM:SS - Define a data e hora local"
#define TXT_TERM_HELP_3_EX                                                     \
  "                               Ex: set_time 2026-05-29 15:30:00"
#define TXT_TERM_HELP_4                                                        \
  "  export_config                - Exporta o codigo de copia das definicoes atuais"
#define TXT_TERM_HELP_5                                                        \
  "  import_config <codigo>       - Restaura definicoes a partir do codigo de 136 caracteres"
#define TXT_TERM_HELP_6                                                        \
  "  export_history               - Exporta o historico de regas por Serie"
#define TXT_TERM_HELP_7                                                        \
  "  clear_history [force]        - Apaga o historico (force repara o FS)"
#define TXT_TERM_HELP_8                                                        \
  "  reboot                       - Reinicia o controlador"
#define TXT_TERM_HELP_9                                                        \
  "  i2c_scan                     - Analisa os dispositivos de hardware ligados"
#define TXT_TERM_HELP_10                                                       \
  "  stop                         - Para imediatamente a rega ativa"
#define TXT_TERM_HELP_11                                                       \
  "  set_zone_name <1-4> <nome>   - Altera o nome de uma zona (1-7 caracteres)"
#define TXT_TERM_HELP_11_EX                                                    \
  "                               Ex: set_zone_name 1 Horta"
#define TXT_TERM_STAT_LOCAL "  Hora Local:  %04d-%02d-%02d %02d:%02d:%02d\r\n"
#define TXT_TERM_STAT_LOCAL_SW                                                 \
  "  Hora Local:  %04d-%02d-%02d %02d:%02d:%02d (apenas na memoria do controlador)\r\n"
#define TXT_TERM_STAT_RTC_OK "  Relogio de Hardware: Ligado e Valido"
#define TXT_TERM_STAT_RTC_SW "  Relogio de Hardware: Desligado (a usar memoria do controlador)"
#define TXT_TERM_STAT_RTC_SW_AGE "  Relogio Interno:     Em uso continuo ha %luh %lum\r\n"
#define TXT_TERM_STAT_RTC_ERR "  Relogio de Hardware: Desligado ou por acertar"
#define TXT_TERM_STAT_RTC_BAT "  Pilha do RTC:        AVISO - Falha detetada (verifique ou substitua a pilha)"
#define TXT_TERM_STAT_MODE "  Modo Ativo:  %s\r\n"
#define TXT_TERM_STAT_SUSP "  Estado Rega: SUSPENSA (Restam %luh %lum)\r\n"
#define TXT_TERM_STAT_SUSP_NO_RTC "  Estado Rega: SUSPENSA (a aguardar hora valida do relogio)"
#define TXT_TERM_STAT_INACTIVE "  Estado Rega: INATIVA (Desativada)"
#define TXT_TERM_STAT_AWAIT_RTC "  Estado Rega: EM ESPERA (a aguardar hora valida para agendar)"
#define TXT_TERM_STAT_SETUP "  Estado Rega: EM ESPERA (configuracao inicial em curso)"
#define TXT_TERM_STAT_NO_ZONES "  Estado Rega: EM ESPERA (nenhuma zona ativa)"
#define TXT_TERM_STAT_ACTIVE                                                   \
  "  Estado Rega: ATIVA (Proxima rega agendada para %04d-%02d-%02d %02d:%02d)\r\n"
#define TXT_TERM_STAT_SKIPPED                                                  \
  "  Ultimo Aviso:   Horario %02d:%02d ignorado (rega ja estava ativa)\r\n"
#define TXT_TERM_STAT_CFG_LOST                                                 \
  "  Definicoes:     AVISO - Falha ao carregar configuracao (reposto em predefinicoes)"
#define TXT_TERM_STAT_ZONES "  Zonas de Rega:"
#define TXT_TERM_STAT_Z_FMT "    Zona %d: [%s] Duracao: %d min - Nome: %.7s\r\n"
#define TXT_TERM_STAT_ACT "  Rega Ativa:  "
#define TXT_TERM_STAT_ACT_NO "Nao"
#define TXT_TERM_STAT_SEP                                                      \
  "======================================================="
#define TXT_TERM_ERR_SET_TIME_ARGS                                             \
  "Erro: Comando set_time requer argumentos: set_time AAAA-MM-DD HH:MM:SS"
#define TXT_TERM_ERR_FORMAT                                                    \
  "Erro: Formato de data/hora incorreto. Use: set_time AAAA-MM-DD HH:MM:SS"
#define TXT_TERM_ERR_YEAR "Erro: Ano fora do intervalo suportado [%d - %d].\r\n"
#define TXT_TERM_ERR_MONTH "Erro: Mes deve estar entre 1 e 12."
#define TXT_TERM_ERR_DAY                                                       \
  "Erro: Dia invalido para o mes e ano especificados (%d/%d/%04d). O limite "  \
  "e %d dias.\r\n"
#define TXT_TERM_ERR_HOUR "Erro: Hora deve estar entre 0 e 23."
#define TXT_TERM_ERR_MIN "Erro: Minuto deve estar entre 0 e 59."
#define TXT_TERM_ERR_SEC "Erro: Segundo deve estar entre 0 e 59."
#define TXT_TERM_TIME_SET                                                      \
  "Hora definida para %04d-%02d-%02d %02d:%02d:%02d (gravada no relogio de hardware).\r\n"
#define TXT_TERM_TIME_SET_SW                                                   \
  "Aviso: Relogio de hardware indisponivel. Hora definida para %04d-%02d-%02d %02d:%02d:%02d apenas na memoria do controlador.\r\n"
#define TXT_TERM_EXPORT_HDR "=== EXPORTACAO DE CONFIGURACOES LAWN&ORDER ==="
#define TXT_TERM_EXPORT_COPY "Copie a linha abaixo para salvaguarda:"
#define TXT_TERM_EXPORT_SEP "==============================================="
#define TXT_TERM_ERR_IMP_FMT                                                   \
  "Erro: Comando import_config requer o codigo de copia de 136 caracteres."
#define TXT_TERM_IMP_OK                                                        \
  "Configuracoes importadas e gravadas na memoria flash."
#define TXT_TERM_ERR_IMP_BLOB                                                  \
  "Erro: Falha na importacao da configuracao. Verifique o formato e a integridade do codigo."
#define TXT_TERM_ERR_IMP_ACTIVE                                                \
  "Erro: Nao e possivel importar configuracoes enquanto a rega esta ativa. Pare a rega primeiro."
#define TXT_TERM_WIPE_WARN                                                     \
  "AVISO: Tem a certeza que deseja apagar permanentemente o historico?"
#define TXT_TERM_WIPE_CONFIRM "Continuar? [y/N]"
#define TXT_TERM_WIPING "A limpar o historico de regas..."
#define TXT_TERM_WIPE_OK "Historico de regas limpo com sucesso."
#define TXT_TERM_WIPE_FAIL "Erro: Falha ao apagar o historico de regas."
#define TXT_TERM_ERR_CLEAR_HIST_ARGS                                           \
  "Erro: Argumento invalido. Use: clear_history [force]"
#define TXT_TERM_ERR_NO_ARGS                                                   \
  "Erro: Este comando nao aceita argumentos."
#define TXT_TERM_ERR_CLEAR_ACTIVE                                              \
  "Erro: Nao e possivel apagar historico enquanto a rega esta ativa. Pare a rega primeiro."
#define TXT_TERM_REBOOT "A reiniciar o controlador Lawn & Order..."
#define TXT_TERM_REBOOT_ACTIVE                                                 \
  "Nota: Rega ativa pausada para reinicio e sera retomada automaticamente (use 'stop' para cancelar)."
#define TXT_TERM_STOP_OK "Rega parada com sucesso."
#define TXT_TERM_STOP_IDLE "Nenhuma rega ativa de momento."
#define TXT_TERM_I2C_FOUND "Dispositivo encontrado em 0x%02X (%s)\r\n"
#define TXT_TERM_I2C_NONE                                                      \
  "Nenhum dispositivo encontrado - verifique cablagem e alimentacao"
#define TXT_TERM_I2C_DONE "Analise concluida: %d dispositivo(s) encontrado(s)\r\n"
#define TXT_TERM_ERR_I2C_ACTIVE                                                \
  "Erro: Nao e possivel executar i2c_scan enquanto a rega esta ativa. Pare a rega primeiro."
#define TXT_TERM_ERR_TIME_ACTIVE                                               \
  "Erro: Nao e possivel alterar a hora enquanto a rega esta ativa. Pare a rega primeiro."
#define TXT_TERM_ERR_ZNAME_ACTIVE                                              \
  "Erro: Nao e possivel alterar o nome das zonas enquanto a rega esta ativa. Pare a rega primeiro."
#define TXT_TERM_ERR_ZNAME_ARGS                                                \
  "Erro: Uso incorreto. Use: set_zone_name <1-4> <nome> (Ex: set_zone_name 1 Horta)"
#define TXT_TERM_ERR_ZNAME_IDX                                                 \
  "Erro: Numero de zona invalido. Use um valor entre 1 e %d.\r\n"
#define TXT_TERM_ERR_ZNAME_LEN                                                 \
  "Erro: Nome demasiado longo (maximo %u caracteres, recebeu %u).\r\n"
#define TXT_TERM_ERR_ZNAME_CHARS                                               \
  "Erro: Nome contem caracteres nao suportados pelo LCD (use apenas ASCII simples, sem acentos, '\\' ou '~')."
#define TXT_TERM_ERR_ZNAME_DUP                                                 \
  "Erro: O nome '%s' ja esta a ser usado pela Zona %d ('%s').\r\n"
#define TXT_TERM_ERR_ZNAME_SAVE                                                \
  "Erro: Falha ao gravar o nome da zona na memoria flash."
#define TXT_TERM_ZNAME_UNCHANGED                                               \
  "Zona %d ja tem o nome '%s' (sem alteracoes).\r\n"
#define TXT_TERM_ZNAME_OK                                                      \
  "Nome da Zona %d alterado para '%s' e gravado na memoria flash.\r\n"

// Modos para o Status do Terminal e Logs
#define TXT_TERM_MODE_INTENSE "Intenso"
#define TXT_TERM_MODE_MEDIUM "Medio"
#define TXT_TERM_MODE_WEAK "Fraco"
#define TXT_TERM_MODE_DISABLED "Desativado"
#define TXT_TERM_MODE_CUSTOM "Personalizado"
#define TXT_TERM_MODE_UNKNOWN "Desconhecido"

// Dias da Semana para Logs Serie
#define TXT_SER_DOW_SUN_SHORT "Dom"
#define TXT_SER_DOW_MON_SHORT "Seg"
#define TXT_SER_DOW_TUE_SHORT "Ter"
#define TXT_SER_DOW_WED_SHORT "Qua"
#define TXT_SER_DOW_THU_SHORT "Qui"
#define TXT_SER_DOW_FRI_SHORT "Sex"
#define TXT_SER_DOW_SAT_SHORT "Sab"

// Logs
#define TXT_LOG_UI_CONFIRM_TAG "Acao confirmada: %s"
#define TXT_LOG_UI_RESET "Reposicao de fabrica pedida - a apagar dados e a reiniciar"
#define TXT_LOG_UI_SKIP_CLOCK "Acerto inicial do relogio ignorado"
#define TXT_LOG_UI_UNKNOWN_ACTION "Acao de menu desconhecida ignorada: '%s'"
#define TXT_LOG_UI_BL_SEC "Luz do ecra definida para %lu s"
#define TXT_LOG_UI_BL_NEVER "Luz do ecra definida para ficar sempre ligada"
#define TXT_LOG_UI_ZONE_SET "Zona %d (%s) atualizada: %s, %u min"
#define TXT_LOG_UI_INTERVAL_SET "Intervalo personalizado definido para cada %u dia(s)"
#define TXT_LOG_UI_CYCLES_SET "Ciclos diarios personalizados definidos para %u"
#define TXT_LOG_UI_SLOT_SET "Horario do ciclo %d definido para %02u:%02u"
#define TXT_LOG_DST_TOGGLED "Horario de verao automatico %s"
#define TXT_LOG_SUSP_SET "Rega automatica em pausa por %d dia(s)"
#define TXT_LOG_SUSP_CANCELED "Pausa na rega cancelada"
#define TXT_LOG_REC_STATE_INV "Dados de retoma invalidos - descartados"
#define TXT_LOG_REC_ZONE_INV "Dados de retoma invalidos - descartados"
#define TXT_LOG_REC_DUR_INV "Dados de retoma invalidos - descartados"
#define TXT_LOG_START_GEN "A iniciar rega %s: %u zona(s), %lu min no total"
#define TXT_LOG_START_ALREADY_ACTIVE "Impossivel iniciar rega: ja existe uma rega ativa"
#define TXT_LOG_START_NO_ZONES                                                 \
  "Impossivel iniciar rega: nenhuma zona ativa com tempo > 0 min"
#define TXT_LOG_START_INV_DUR "Impossivel iniciar rega: duracao invalida (%u min)"
#define TXT_LOG_START_CUSTOM "A iniciar rega personalizada: Zonas [%s], %u min cada"
#define TXT_LOG_START_TEST_ALL "A iniciar teste para todas as %d zonas (%lu s cada)"
#define TXT_LOG_START_TEST_ONE "A iniciar teste para Zona %d (%s) por %lu s"
#define TXT_LOG_WATER_INT "Rega parada antes do fim"
#define TXT_LOG_ZONE_OOB "Zona invalida %u (valido 1-%u) - a parar"
#define TXT_LOG_ZONE_MAX_CAP "Zona %u excedeu limite de seguranca (%lu s) - a desligar"
#define TXT_LOG_ZONE_DONE_WAIT                                                 \
  "Zona %d concluida - pausa de %lu s antes da proxima zona"
#define TXT_LOG_CYCLE_DONE "Rega concluida"
#define TXT_LOG_CYCLE_NO_DUR                                                   \
  "Parada antes de 30 s - curta demais para o historico"
#define TXT_LOG_HIST_MOUNT_FAIL "Falha ao abrir o armazenamento do historico"
#define TXT_LOG_HIST_FORMATTED                                                 \
  "Armazenamento do historico vazio ou danificado - preparado de raiz"
#define TXT_LOG_HIST_FORMAT_FAIL "Falha ao preparar o armazenamento do historico"
#define TXT_LOG_HIST_NVS_LOAD                                                  \
  "Carregado(s) %d registo(s) do historico (cache rapida)"
#define TXT_LOG_HIST_FS_LOAD                                                   \
  "Carregado(s) %d registo(s) do ficheiro de historico (%s)"
#define TXT_LOG_HIST_FS_REASON_REPLAY "recuperados registos pendentes"
#define TXT_LOG_HIST_FS_REASON_REBUILD "cache rapida reconstruida"
#define TXT_LOG_HIST_DISK_BUSY                                                 \
  "Armazenamento ocupado - registo guardado em memoria temporaria"
#define TXT_LOG_HIST_Q_FULL                                                    \
  "Memoria temporaria cheia - registo mais recente perdido"
#define TXT_LOG_HIST_ROT_START                                                 \
  "Historico atingiu o limite (%u registos) - a limpar antigos"
#define TXT_LOG_HIST_ROT_OPEN_FAIL                                             \
  "Falha ao limpar historico antigo - registo guardado"
#define TXT_LOG_HIST_FILE_ERR "Falha ao gravar registo no ficheiro de historico"
#define TXT_LOG_HIST_NOT_READY "Armazenamento do historico indisponivel"
#define TXT_LOG_HIST_SKIP_NO_RTC                                               \
  "Rega nao guardada no historico: hora do relogio nao definida"
#define TXT_LOG_HIST_LOGGED "Registo %s guardado (%04u-%02u-%02u %02u:%02u): %s"
#define TXT_LOG_HIST_WIPED "Todos os registos do historico apagados"
#define TXT_LOG_HIST_CLEAR_ACTIVE "Limpeza do historico rejeitada com rega ativa"
#define TXT_LOG_HIST_ROT_CORRUPT_SUM                                           \
  "Removida(s) %u linha(s) danificada(s) na limpeza do historico"
#define TXT_LOG_HIST_ROT_DONE                                                  \
  "Limpeza do historico concluida (%d registos mantidos)"
#define TXT_LOG_HIST_RENAME_FAIL                                               \
  "Falha ao atualizar ficheiro apos limpeza - original mantido"
#define TXT_LOG_HIST_EXPORT_FAIL                                               \
  "Falha ao abrir ficheiro de historico para exportacao"
#define TXT_TERM_HIST_HDR "--- HISTORICO LAWN&ORDER ---"
#define TXT_TERM_HIST_CSV_HDR "Data,Tipo,Z1(min),Z2(min),Z3(min),Z4(min)"
#define TXT_TERM_HIST_EMPTY "Historico vazio."
#define TXT_TERM_HIST_UNAVAIL                                                  \
  "Erro: Armazenamento do historico indisponivel. Use 'clear_history force' para formatar."
#define TXT_TERM_HIST_EXPORT_END "--- FIM: %d registos ---\r\n"
#define TXT_LOG_I2C_SDA_STUCK                                                  \
  "Linha de dados (SDA) ainda bloqueada - verifique a cablagem"
#define TXT_LOG_I2C_SCL_STUCK                                                  \
  "Linha de relogio (SCL) ainda bloqueada - verifique a cablagem"
#define TXT_LOG_I2C_SCAN_NONE                                                  \
  "Nenhum dispositivo encontrado - verifique cabos e alimentacao"
#define TXT_LOG_I2C_SCAN_ACTIVE "Analise I2C rejeitada com rega ativa"
#define TXT_LOG_I2C_SCAN_SUMMARY "Encontrado(s) %u dispositivo(s) ligado(s): %s"
#define TXT_LOG_I2C_REC_START                                                  \
  "A reiniciar ligacao bloqueada aos dispositivos..."
#define TXT_LOG_I2C_REC_DONE "Ligacao aos dispositivos restabelecida"
#define TXT_LOG_I2C_REC_FAIL                                                   \
  "Falha ao restabelecer ligacao aos dispositivos - verifique cablagem"
#define TXT_LOG_SYS_BOOT                                                       \
  "Lawn & Order %s (compilado %s) a iniciar - motivo: %s"
#define TXT_LOG_WDT_INIT_FAIL                                                  \
  "Falha ao iniciar protecao contra bloqueios (%s)"
#define TXT_LOG_WDT_ADD_FAIL                                                   \
  "Falha ao ligar ciclo principal a protecao (%s)"
#define TXT_LOG_WDT_RESUME_FAIL                                                \
  "Falha ao religar ciclo principal a protecao apos formatacao"
#define TXT_LOG_SUSP_EXP_CLR "Pausa guardada ja expirou - limpa"
#define TXT_LOG_SUSP_KEPT_NO_CLK                                               \
  "Rega continua em pausa ate a hora ser valida"
#define TXT_LOG_SUSP_BOOT_ACTIVE                                               \
  "Rega em pausa ate %04d-%02d-%02d %02d:%02d"
#define TXT_LOG_SYS_READY "Arranque concluido - controlador pronto"
#define TXT_LOG_BTN_STUCK_BOOT "Botao de controlo bloqueado no arranque"
#define TXT_LOG_SLOW_LOOP "Sistema respondeu lentamente (%lu s)"
#define TXT_LOG_RTC_NOT_FOUND                                                  \
  "Relogio externo nao encontrado - a usar relogio interno (agendamento em pausa ate acerto)"
#define TXT_LOG_RTC_BAT_LOW                                                    \
  "Relogio perdeu energia (verifique a pilha) - acerte a data e hora"
#define TXT_LOG_RTC_READ_CORRUPT                                               \
  "Relogio deu data/hora invalida (%04d-%02d-%02d %02d:%02d:%02d)"
#define TXT_LOG_RTC_OK                                                         \
  "Relogio sincronizado: %04d-%02d-%02d %02d:%02d:%02d (%s)"
#define TXT_LOG_RTC_HOT_DETECT "A procurar relogio de hardware..."
#define TXT_LOG_RTC_HOT_FOUND "Relogio de hardware ligado"
#define TXT_LOG_RTC_HOT_SYNC                                                   \
  "Relogio sincronizado com modulo ligado: %04d-%02d-%02d %02d:%02d:%02d"
#define TXT_LOG_RTC_HOT_RESTORED                                               \
  "Hora do controlador reposta no relogio de hardware ligado"
#define TXT_LOG_RTC_BAT_FAIL_REC                                               \
  "Relogio perdeu energia (verifique a pilha) - hora reposta da memoria"
#define TXT_LOG_RTC_BAT_FAIL_RAM                                               \
  "Pilha do relogio falhou e a hora foi perdida - acerte a data e hora"
#define TXT_LOG_RTC_I2C_CORRUPT                                                \
  "Relogio deu leituras invalidas 3 vezes (%04d-%02d-%02d %02d:%02d:%02d) - a reiniciar ligacao"
#define TXT_LOG_RTC_TIME_JUMP                                                  \
  "Hora do relogio saltou inesperadamente - agendamento atualizado"
#define TXT_LOG_RTC_SAVE_ATTEMPT "A gravar hora no relogio..."
#define TXT_LOG_RTC_TIME_SET                                                   \
  "Hora definida para %04d-%02d-%02d %02d:%02d:%02d (gravada no relogio)"
#define TXT_LOG_RTC_TIME_SET_SW                                                \
  "Hora definida para %04d-%02d-%02d %02d:%02d:%02d (apenas memoria, relogio indisponivel)"
#define TXT_LOG_RTC_INVALID_SET                                                \
  "Hora invalida rejeitada (%04u-%02u-%02u %02u:%02u:%02u)"
#define TXT_LOG_RTC_SET_ACTIVE "Acerto de hora rejeitado com rega ativa"
#define TXT_LOG_RTC_SW_FALLBACK_AGE "Relogio externo continua ausente - a usar relogio interno ha %lu h"
#define TXT_LOG_SUSP_CLR_TIME_SET                                              \
  "Pausa limpa porque a nova hora ultrapassa a data de fim"
#define TXT_LOG_SCHED_SUSP_EXP "Pausa terminou - rega automatica reativada"
#define TXT_LOG_SCHED_DUP_BLOCK                                                \
  "Rega das %02d:%02d ja concluida - ignorada"
#define TXT_LOG_SCHED_AUTO_START "A iniciar rega agendada para %02d:%02d"
#define TXT_LOG_SCHED_CATCHUP "A iniciar rega em atraso das %02d:%02d (recuperacao)"
#define TXT_LOG_SCHED_COLLISION_SKIP                                           \
  "Horario %02d:%02d ignorado - ja existe uma rega ativa"
#define TXT_LOG_SCHED_COLLISION_DEFER                                          \
  "Horario %02d:%02d adiado ate terminar a rega atual"
#define TXT_LOG_SCHED_MODE_CHG                                                 \
  "Agendamento atualizado (%s) - proxima rega as %02d:%02d"
#define TXT_LOG_SCHED_MODE_CHG_OFF                                             \
  "Agendamento atualizado (%s) - sem rega automatica"
#define TXT_LOG_SCHED_MODE_WAIT_CLK                                            \
  "Modo alterado para %s (a aguardar hora valida)"
#define TXT_LOG_SCHED_CYCLE_DONE                                               \
  "Ciclo concluido - proxima rega automatica as %02d:%02d"
#define TXT_LOG_SCHED_CYCLE_DONE_OFF                                           \
  "Ciclo concluido - rega automatica desativada"
#define TXT_LOG_SCHED_REC_DUR                                                  \
  "Retoma ignorada: tempo restante (%lu min) fora do limite (1-%lu min)"
#define TXT_LOG_SCHED_REC_MODE "Retoma ignorada: modo invalido (%u)"
#define TXT_LOG_SCHED_REC_BACKWARD                                             \
  "Retoma ignorada: hora atual anterior ao inicio do ciclo"
#define TXT_LOG_SCHED_REC_AGE                                                  \
  "Retoma ignorada: ciclo interrompido antigo demais (%lu min, limite %lu min)"
#define TXT_LOG_SCHED_REC_MISSED                                               \
  "Retoma ignorada: passou um horario mais recente sem energia"
#define TXT_LOG_SCHED_REC_GAP                                                  \
  "Retoma ignorada: tempo restante mais %lu min sobrepoe-se ao proximo horario"
#define TXT_LOG_SCHED_CUSTOM_DAY                                               \
  "Dia inicial personalizado definido para %04d-%02d-%02d (a cada %u dia(s))"
#define TXT_LOG_NVS_NS_FAIL                                                    \
  "Falha ao abrir armazenamento de definicoes - alteracoes nao serao guardadas"
#define TXT_LOG_NVS_READY "Armazenamento de definicoes pronto"
#define TXT_LOG_NVS_EMPTY                                                      \
  "Sem definicoes guardadas (primeiro arranque) - a usar predefinicoes"
#define TXT_LOG_NVS_SIZE_MISMATCH                                              \
  "Formato das definicoes mudou - a usar predefinicoes"
#define TXT_LOG_NVS_VER_MISMATCH                                               \
  "Formato guardado v%u diferente de v%u - a usar predefinicoes"
#define TXT_LOG_NVS_BOOL_INV                                                   \
  "Definicoes tinham opcoes invalidas - a usar predefinicoes"
#define TXT_LOG_NVS_LOADED "Definicoes carregadas (Modo: %s, Pausa: %s)"
#define TXT_LOG_NVS_BACKUP_USED                                                \
  "Copia principal danificada - definicoes recuperadas da copia de reserva"
#define TXT_LOG_NVS_LOAD_FAILED                                                \
  "Falha ao carregar definicoes guardadas - sistema reposto em predefinicoes (Desativado)"
#define TXT_LOG_NVS_UPDATED "Definicoes guardadas (Modo: %s)"
#define TXT_LOG_NVS_WRITE_FAIL "Falha ao guardar %s"
#define TXT_LOG_NVS_PART_CFG "definicoes"
#define TXT_LOG_NVS_PART_HIST "cache do historico"
#define TXT_LOG_NVS_PART_TRIG "protecao contra repeticao"
#define TXT_LOG_NVS_PART_RECV "estado de retoma"
#define TXT_LOG_NVS_PART_IMP "definicoes importadas"
#define TXT_LOG_NVS_IMP_INV_LEN                                                \
  "Importacao rejeitada: recebeu %u caracteres, precisa de %u"
#define TXT_LOG_NVS_IMP_BAD_HEX                                                \
  "Importacao rejeitada: caractere invalido na posicao %u"
#define TXT_LOG_NVS_IMP_BAD_BOOL                                               \
  "Importacao rejeitada: valor verdadeiro/falso invalido"
#define TXT_LOG_NVS_IMP_INV_VER                                                \
  "Importacao rejeitada: versao v%u incompativel com v%u"
#define TXT_LOG_NVS_IMP_OK                                                     \
  "Definicoes importadas e guardadas (Modo: %s)"
#define TXT_LOG_NVS_IMP_INV_MODE "Definicoes rejeitadas: modo invalido (%u)"
#define TXT_LOG_NVS_IMP_INV_FIELD                                              \
  "Importacao rejeitada: valor invalido em %s"
#define TXT_LOG_NVS_ZONE_DUR_INV                                               \
  "Duracao guardada da zona %d (%u min) excede limite (%u min) - zona desativada"
#define TXT_IMP_FLD_BACKLIGHT "tempo de luz do ecra"
#define TXT_IMP_FLD_SUSP_END "data de fim da suspensao"
#define TXT_IMP_FLD_REF_DAY "data de referencia do intervalo"
#define TXT_IMP_FLD_ZONE_DUR "duracao da zona"
#define TXT_IMP_FLD_INTERVAL "dias de intervalo personalizado"
#define TXT_IMP_FLD_SLOTS "ciclos diarios personalizados"
#define TXT_IMP_FLD_TIME "hora de agendamento"
#define TXT_IMP_FLD_ZONE_NAME "nome da zona"
#define TXT_LOG_NVS_ZONE_NAME_INV                                              \
  "Definicoes rejeitadas: nome de zona invalido ou duplicado"
#define TXT_NVS_RSN_SIZE "tamanho invalido"
#define TXT_NVS_RSN_VER "versao incompativel"
#define TXT_NVS_RSN_BOOL "estado invalido"
#define TXT_LOG_NVS_OVERLAP                                                    \
  "Definicoes rejeitadas: horarios personalizados sobrepoem-se"
#define TXT_LOG_NVS_CUSTOM_RESPACED                                            \
  "Horarios personalizados ajustados para evitar sobreposicao"
#define TXT_LOG_NVS_HIST_INV                                                   \
  "Memoria rapida do historico incompativel - a reconstruir"
#define TXT_LOG_NVS_CRC_FAIL                                                   \
  "Dados guardados (%s) danificados - descartados"
#define TXT_LOG_NVS_TRIG_CORRUPT                                               \
  "Dados de protecao de horario danificados - repostos"
#define TXT_LOG_NVS_RECV_CORRUPT                                               \
  "Dados de retoma danificados (%s) - descartados"
#define TXT_LOG_NVS_IMP_ACTIVE "Importacao rejeitada com rega ativa"
#define TXT_LOG_REC_MAX_RETRY                                                  \
  "Retoma cancelada apos %u arranques falhados (limite de seguranca)"
#define TXT_LOG_REC_STABLE                                                     \
  "Zona concluida sem falhas - contador de falhas limpo"
#define TXT_LOG_HIST_FS_PRESERVED                                              \
  "Falha ao abrir historico - dados protegidos"
#define TXT_LOG_HIST_PEND_REPLAY                                               \
  "Recuperado(s) %d registo(s) do historico pendentes antes da falha de energia"
#define TXT_LOG_TERM_REBOOT "Reinicio pedido via terminal - a reiniciar"
#define TXT_LOG_ZONE_NAME_ACTIVE                                               \
  "Alteracao de nome de zona rejeitada com rega ativa"
#define TXT_LOG_ZONE_NAME_TOO_LONG                                             \
  "Alteracao de nome rejeitada: %u caracteres excede limite de %u"
#define TXT_LOG_ZONE_NAME_BAD_CHAR                                             \
  "Alteracao de nome rejeitada: caractere nao suportado pelo LCD"
#define TXT_LOG_ZONE_NAME_DUP                                                  \
  "Alteracao de nome rejeitada: '%s' ja esta em uso pela Zona %d ('%s')"
#define TXT_LOG_ZONE_NAME_SET "Zona %d renomeada: '%s' -> '%s'"
#define TXT_TERM_WIPE_EXPIRED "Confirmacao expirada. Limpeza de historico cancelada."
