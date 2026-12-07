#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <limits.h>
#include <ctype.h>
#include "../include/simulador.h"
#include "../include/escalonador.h"
#include "../include/gantt.h"
#include "../include/escalonabilidade.h"

/*
 * ---------------------------------------------------------------------------
 * Simulador multitarefa preemptivo - projeto B
 * ---------------------------------------------------------------------------
 * Fluxo de um tick (avancar_tick):
 *
 *   0. (modo debug) salva o snapshot de UNDO, antes de qualquer fase;
 *   1. aplica reabastecimentos dos servidores SS;
 *   2. desbloqueia tarefas cuja E/S terminou;
 *   3. ativam-se tarefas periodicas, aperiodicas e esporadicas e os
 *      periodos dos servidores (BS/PS/DS/SS);
 *   4. processa eventos de sincronizacao (mutex, E/S, mensagens);
 *   5. atualiza-se o estado de prontidao dos servidores;
 *   6. verificam-se deadlines;
 *   7. escalona as CPUs livres;
 *   8. aplica preempcoes (RM/EDF/FCFS);
 *   9. registra EVT_QUANTUM de quem realmente perdeu a CPU por quantum;
 *  10. salva o snapshot VISUAL da fatia [t, t+1) (usado pelo Gantt);
 *  11. executa um tick nas CPUs;
 *  12. incrementa o relogio global.
 *
 * Os dois historicos sao separados de proposito: o visual precisa do estado
 * ja escalonado do tick, enquanto o undo precisa do estado anterior a ele
 * (restaurar o visual repetiria as fases 1-9 do tick e duplicaria acoes).
 *
 * As tarefas periodicas e os servidores sao as unicas entidades escalonaveis
 * diretamente. Tarefas aperiodicas/esporadicas ficam em uma fila global e sao
 * retiradas dela pelo servidor que for escalonado (requisito 2.2 do projeto B).
 * ---------------------------------------------------------------------------
 */

/*---------- helpers de fila global de carga aperiodica ----------*/

static int fila_contem(const Simulador* sim, int idx) {
    for (const QueueNode* n = sim->prontos; n; n = n->next) {
        if ((int)(intptr_t)n->data == idx + 1) return 1;
    }
    return 0;
}

static void fila_enfileirar(Simulador* sim, int idx) {
    if (fila_contem(sim, idx)) return;
    enqueue(&sim->prontos, (void*)(intptr_t)(idx + 1));
}

static int fila_remover(Simulador* sim, int idx) {
    QueueNode** pp = &sim->prontos;
    while (*pp) {
        if ((int)(intptr_t)(*pp)->data == idx + 1) {
            QueueNode* morto = *pp;
            *pp = morto->next;
            free(morto);
            return 1;
        }
        pp = &(*pp)->next;
    }
    return 0;
}

static void fila_limpar(Simulador* sim) {
    while (sim->prontos) {
        QueueNode* n = sim->prontos;
        sim->prontos = n->next;
        free(n);
    }
}

/* Comparacao de nomes sem diferenciar maiusculas/minusculas. */
static int nomes_iguais_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int eh_inteiro_str(const char* s) {
    if (!s || !*s) return 0;
    if (*s == '-' || *s == '+') s++;
    if (!*s) return 0;
    for (; *s; s++) if (!isdigit((unsigned char)*s)) return 0;
    return 1;
}

/*---------- eventos / utilidades ----------*/

int ehHex(char* str) {
    if (strlen(str) != 6) return 0;
    for (int i = 0; i < 6; i++) {
        char c = str[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

static void falha_memoria(void) {
    fprintf(stderr, "Erro: memoria insuficiente para continuar a simulacao.\n");
    exit(1);
}

static void registrar_evento(Simulador* sim, int tick, int id_tarefa, int cpu,
                             TipoEvento tipo) {
    if (sim->qtde_eventos >= sim->cap_eventos) {
        sim->cap_eventos = sim->cap_eventos ? sim->cap_eventos * 2 : 128;
        EventoGantt* novo = (EventoGantt*)realloc(sim->eventos,
                                sim->cap_eventos * sizeof(EventoGantt));
        if (!novo) falha_memoria();
        sim->eventos = novo;
    }
    EventoGantt* e = &sim->eventos[sim->qtde_eventos++];
    e->tick = tick;
    e->id_tarefa = id_tarefa;
    e->cpu = cpu;
    e->tipo = tipo;
    e->recurso = -1;
}

/* Registra um evento associado a um mutex/canal. */
static void registrar_evento_rec(Simulador* sim, int tick, int id_tarefa,
                                 TipoEvento tipo, int recurso) {
    registrar_evento(sim, tick, id_tarefa, -1, tipo);
    sim->eventos[sim->qtde_eventos - 1].recurso = recurso;
}

/*
 * Guarda um bloco de memoria que deixou de ser usado pelo estado atual mas
 * ainda pode ser referenciado por snapshots (ex.: lista de eventos
 * substituida no debug). Ele e liberado apenas em simulador_liberar.
 */
static void reter_memoria(Simulador* sim, void* p) {
    if (!p) return;
    if (sim->qtde_retidos >= sim->cap_retidos) {
        int ncap = sim->cap_retidos ? sim->cap_retidos * 2 : 16;
        void** novo = (void**)realloc(sim->retidos, ncap * sizeof(void*));
        if (!novo) falha_memoria();
        sim->retidos = novo;
        sim->cap_retidos = ncap;
    }
    sim->retidos[sim->qtde_retidos++] = p;
}

static int eh_servidor(const TaskControlBlock* t) {
    return t->servidor != SERV_NENHUM;
}

static int eh_carga_aperiodica(const TaskControlBlock* t) {
    return !eh_servidor(t) &&
           (t->tipo == TIPO_APERIODICA || t->tipo == TIPO_ESPORADICA);
}

/*---------- servidores ----------*/

/*
 * Uma tarefa atendida por um servidor continua "presa" a ele enquanto estiver
 * em atendimento (mesmo quando preemptada por uma tarefa periodica), de modo
 * que nenhum outro servidor pode retira-la da fila (requisito 2.2).
 */
static int tarefa_servida_valida(const Simulador* sim, const TaskControlBlock* s) {
    if (s->atendendo < 0 || s->atendendo >= sim->qtde_tarefas) return 0;
    const TaskControlBlock* a = &sim->tarefas[s->atendendo];
    int s_idx = (int)(s - sim->tarefas);
    return a->restante > 0 && a->servidor_dono == s_idx;
}

/* O servidor possui trabalho? (tarefa ja reservada ou fila global nao vazia) */
static int servidor_tem_trabalho(Simulador* sim, int i) {
    TaskControlBlock* s = &sim->tarefas[i];
    if (s->atendendo >= 0 && !tarefa_servida_valida(sim, s)) {
        /* limpeza defensiva de uma reserva invalida */
        s->atendendo = -1;
    }
    if (tarefa_servida_valida(sim, s)) return 1;
    return sim->prontos != NULL;
}

/* Abre um intervalo ativo do Sporadic Server. */
static void ss_abrir_burst(Simulador* sim, int i) {
    TaskControlBlock* s = &sim->tarefas[i];
    s->ss_em_burst = 1;
    s->ss_burst_inicio = sim->tick;
    s->ss_burst_consumido = 0;
}

/*
 * Fecha o intervalo ativo do Sporadic Server e agenda o reabastecimento da
 * capacidade consumida para RT = inicio_do_intervalo + periodo (requisito 2.8
 * do capitulo de escalonamento de tempo real). Se RT ja passou, a capacidade e
 * reposta imediatamente.
 */
static void ss_fechar_burst(Simulador* sim, int i) {
    TaskControlBlock* s = &sim->tarefas[i];
    if (!s->ss_em_burst) return;

    int consumido = s->ss_burst_consumido;
    int rt = s->ss_burst_inicio + s->periodo;
    s->ss_em_burst = 0;
    s->ss_burst_consumido = 0;

    if (consumido <= 0) return;

    if (rt <= sim->tick) {
        s->capacidade += consumido;
        if (s->capacidade > s->capacidade_max) s->capacidade = s->capacidade_max;
        registrar_evento(sim, sim->tick, i, -1, EVT_REABASTECIMENTO);
        return;
    }

    if (s->qtde_ss_rep >= MAX_REABASTECIMENTOS) {
        /*
         * Limite de seguranca: soma a quantidade ao reabastecimento mais
         * antigo em vez de perder capacidade (mantem o comportamento
         * conservador). O caso e extremamente raro (varios intervalos ativos
         * pendentes ao mesmo tempo).
         */
        int antigo = 0;
        for (int k = 1; k < s->qtde_ss_rep; k++)
            if (s->ss_rep_tick[k] < s->ss_rep_tick[antigo]) antigo = k;
        s->ss_rep_qtd[antigo] += consumido;
        if (s->ss_rep_qtd[antigo] > s->capacidade_max)
            s->ss_rep_qtd[antigo] = s->capacidade_max;
        return;
    }

    s->ss_rep_tick[s->qtde_ss_rep] = rt;
    s->ss_rep_qtd[s->qtde_ss_rep] = consumido;
    s->qtde_ss_rep++;
}

/* Aplica os reabastecimentos vencidos de todos os servidores esporadicos. */
static void tratar_reabastecimentos(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        TaskControlBlock* s = &sim->tarefas[i];
        if (s->rejeitada || s->servidor != SERV_ESPORADICO) continue;

        int k = 0;
        while (k < s->qtde_ss_rep) {
            if (s->ss_rep_tick[k] <= sim->tick) {
                s->capacidade += s->ss_rep_qtd[k];
                if (s->capacidade > s->capacidade_max)
                    s->capacidade = s->capacidade_max;

                registrar_evento(sim, sim->tick, i, -1, EVT_REABASTECIMENTO);

                for (int j = k; j + 1 < s->qtde_ss_rep; j++) {
                    s->ss_rep_tick[j] = s->ss_rep_tick[j + 1];
                    s->ss_rep_qtd[j] = s->ss_rep_qtd[j + 1];
                }
                s->qtde_ss_rep--;
            } else {
                k++;
            }
        }
    }
}

/* Inicio de um periodo de um servidor. */
static void iniciar_periodo_servidor(Simulador* sim, int i) {
    TaskControlBlock* s = &sim->tarefas[i];
    s->server_ativo = 1;
    s->ativacoes++;

    /*
     * PS e DS recuperam a capacidade maxima no inicio de cada periodo.
     * O SS nao: sua capacidade e reabastecida pelos intervalos ativos.
     */
    if (s->servidor != SERV_ESPORADICO) {
        s->capacidade = s->capacidade_max;
    } else if (s->capacidade > s->capacidade_max) {
        s->capacidade = s->capacidade_max;
    }

    /*
     * O deadline do SS nao segue multiplos fixos do periodo: ele e definido
     * quando o servidor fica pronto (ver atualizar_servidor), senao uma
     * carga que chega no fim do periodo ganharia prioridade indevida no EDF.
     */
    if (s->servidor != SERV_ESPORADICO)
        s->deadline_abs = sim->tick + ((s->prazo > 0) ? s->prazo : s->periodo);
}

/*
 * Atualiza o estado de prontidao de um servidor.
 *
 *  - BS : pronto sempre que houver carga aperiodica, com prioridade minima;
 *  - PS : pronto enquanto tiver capacidade no periodo; se nao houver carga,
 *         perde a capacidade restante e so volta no proximo periodo;
 *  - DS : pronto enquanto tiver capacidade; a capacidade nao usada e
 *         preservada dentro do periodo;
 *  - SS : pronto enquanto tiver capacidade; capacidade preservada e
 *         reabastecida pelos intervalos ativos.
 */
static void atualizar_servidor(Simulador* sim, int i) {
    TaskControlBlock* s = &sim->tarefas[i];
    if (s->rejeitada || !eh_servidor(s)) return;
    if (s->estado == TASK_EXECUTANDO) return;

    EstadoTarefa antes = s->estado;

    if (s->atendendo >= 0 && !tarefa_servida_valida(sim, s)) s->atendendo = -1;

    if (!s->server_ativo) {
        s->estado = TASK_INATIVO;
        return;
    }

    int tem = servidor_tem_trabalho(sim, i);

    if (s->servidor == SERV_BACKGROUND) {
        s->estado = tem ? TASK_PRONTO : TASK_INATIVO;
        if (s->estado == TASK_PRONTO && antes != TASK_PRONTO)
            s->tempo_fila = sim->tick;
        return;
    }

    /* Polling Server: sem carga no inicio do periodo, a capacidade e perdida. */
    if (s->servidor == SERV_POLLING && !tem) {
        s->capacidade = 0;
        s->server_ativo = 0;
    }

    if (s->capacidade > 0 && s->server_ativo && tem)
        s->estado = TASK_PRONTO;
    else
        s->estado = TASK_INATIVO;

    /* para o FCFS, registra quando o servidor passou a estar pronto */
    if (s->estado == TASK_PRONTO && antes != TASK_PRONTO)
        s->tempo_fila = sim->tick;

    if (s->servidor == SERV_ESPORADICO) {
        /*
         * O intervalo ativo (burst) so e aberto quando o SS realmente ganha
         * uma CPU (assumir_cpu). Aqui apenas se fecha o intervalo quando nao
         * ha mais carga/capacidade.
         */
        if (s->ss_em_burst && (!tem || s->capacidade <= 0))
            ss_fechar_burst(sim, i);

        /* novo deadline relativo ao instante em que o SS ficou pronto */
        if (s->estado == TASK_PRONTO && antes != TASK_PRONTO && !s->ss_em_burst)
            s->deadline_abs = sim->tick + ((s->prazo > 0) ? s->prazo : s->periodo);
    }
}

static void atualizar_servidores(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++)
        atualizar_servidor(sim, i);
}

/*
 * Politica de escolha da carga aperiodica/esporadica por um servidor.
 * Retorna 1 se 'a' deve ser atendida antes de 'b'.
 *
 *  - EDF : menor deadline absoluto (tarefas sem prazo sao as ultimas);
 *  - RM/FCFS : FIFO (menor tempo de permanencia na fila).
 *
 * Empates seguem os mesmos criterios gerais do projeto: deadline, instante de
 * ativacao, duracao e ID.
 */
static int carga_mais_prioritaria(const Simulador* sim, int a, int b,
                                  const char* algoritmo) {
    const TaskControlBlock* ta = &sim->tarefas[a];
    const TaskControlBlock* tb = &sim->tarefas[b];

    if (strcmp(algoritmo, "EDF") == 0) {
        int da = (ta->prazo > 0) ? ta->deadline_abs : INT_MAX;
        int db = (tb->prazo > 0) ? tb->deadline_abs : INT_MAX;
        if (da != db) return da < db;
    } else {
        if (ta->tempo_fila != tb->tempo_fila)
            return ta->tempo_fila < tb->tempo_fila;
    }
    if (ta->deadline_abs != tb->deadline_abs)
        return ta->deadline_abs < tb->deadline_abs;
    if (ta->ativacao_abs != tb->ativacao_abs)
        return ta->ativacao_abs < tb->ativacao_abs;
    if (ta->duracao != tb->duracao) return ta->duracao < tb->duracao;
    if (ta->id != tb->id) return ta->id < tb->id;
    return strcmp(ta->nome, tb->nome) < 0;
}

/* Retira da fila global a carga mais prioritaria para o servidor. */
static int retirar_melhor_aperiodica(Simulador* sim) {
    int melhor = -1;
    for (QueueNode* n = sim->prontos; n; n = n->next) {
        int idx = (int)(intptr_t)n->data - 1;
        if (idx < 0 || idx >= sim->qtde_tarefas) continue;
        if (melhor == -1 ||
            carga_mais_prioritaria(sim, idx, melhor, sim->operacoes.nome))
            melhor = idx;
    }
    if (melhor >= 0) fila_remover(sim, melhor);
    return melhor;
}

/*---------- ativacoes ----------*/

static void ativar_tarefa_periodica(Simulador* sim, int i) {
    TaskControlBlock* t = &sim->tarefas[i];

    t->ativacoes++;
    t->ativacao_abs = sim->tick;
    t->restante = t->duracao;
    t->corrido = 0;
    t->deadline_abs = (t->prazo > 0) ? sim->tick + t->prazo : -1;
    t->perdeu_prazo = 0;
    t->quantum_cont = 0;
    t->tempo_fila = sim->tick;
    t->estado = TASK_PRONTO;
    t->cpu = -1;
    t->prox_acao = 0; // a lista de eventos recomeca a cada ativacao
    t->bloq_motivo = BLOQ_NENHUM;
    t->bloq_recurso = -1;

    registrar_evento(sim, sim->tick, i, -1, EVT_CHEGADA);
}

/*
 * Ativa uma ocorrencia de tarefa aperiodica/esporadica.
 * `ativ_abs` e o instante em que a ocorrencia foi criada (para o deadline);
 * `emitir_chegada` indica se o marcador de chegada deve ser registrado agora
 * (quando a ocorrencia ficou pendente por sobreposicao, a chegada ja foi
 * registrada no instante em que ela ocorreu).
 */
static void ativar_carga_aperiodica(Simulador* sim, int i, int ativ_abs,
                                    int emitir_chegada) {
    TaskControlBlock* t = &sim->tarefas[i];

    t->ativacoes++;
    t->ativacao_abs = ativ_abs;
    t->restante = t->duracao;
    t->corrido = 0;
    t->deadline_abs = (t->prazo > 0) ? ativ_abs + t->prazo : -1;
    t->perdeu_prazo = 0;
    t->quantum_cont = 0;
    t->tempo_fila = sim->tick;
    t->estado = TASK_PRONTO;
    t->cpu = -1;
    t->servidor_dono = -1;
    t->prox_acao = 0;
    t->bloq_motivo = BLOQ_NENHUM;
    t->bloq_recurso = -1;

    fila_enfileirar(sim, i);

    if (emitir_chegada)
        registrar_evento(sim, sim->tick, i, -1, EVT_CHEGADA);
}

static void tratar_ativacoes(Simulador* sim) {
    int n = sim->qtde_tarefas;

    /* 1) Tarefas comuns (periodicas, aperiodicas e esporadicas). */
    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (t->rejeitada || eh_servidor(t)) continue;

        if (t->tipo == TIPO_PERIODICA) {
            if (t->periodo <= 0 || t->execucoes >= MAX_EXECUCOES) continue;

            while (t->proxima_ativ <= sim->tick) {
                t->proxima_ativ += t->periodo;
                /*
                 * Se a ativacao anterior ainda estiver executando (periodo
                 * menor que a duracao), esta ativacao e perdida, como no
                 * projeto A. A tarefa que perdeu prazo continua executando.
                 */
                if (t->estado == TASK_INATIVO)
                    ativar_tarefa_periodica(sim, i);
            }
        } else if (t->tipo == TIPO_APERIODICA) {
            if (t->ativacoes == 0 && t->execucoes == 0 &&
                t->estado == TASK_INATIVO && sim->tick >= t->ingresso)
                ativar_carga_aperiodica(sim, i, t->ingresso, 1);

        } else if (t->tipo == TIPO_ESPORADICA) {
            while (t->ocorrencias_processadas < t->qtde_ocorrencias &&
                   t->ingresso + t->ocorrencias[t->ocorrencias_processadas] <= sim->tick) {
                int abs = t->ingresso + t->ocorrencias[t->ocorrencias_processadas];
                t->ocorrencias_processadas++;

                int ocupada = (t->estado == TASK_PRONTO ||
                               t->estado == TASK_EXECUTANDO ||
                               t->qtde_ativ_pendentes > 0);

                if (ocupada) {
                    if (t->qtde_ativ_pendentes < MAX_ATIV_PENDENTES) {
                        t->ativ_pendentes[t->qtde_ativ_pendentes++] = abs;
                    } else {
                        printf("Aviso: tarefa esporadica '%s' excedeu o limite de "
                               "ocorrencias sobrepostas; a ocorrencia de t=%d foi "
                               "descartada.\n", t->nome, abs);
                    }
                    /* A chegada ocorreu agora, mesmo que o atendimento espere. */
                    registrar_evento(sim, sim->tick, i, -1, EVT_CHEGADA);
                } else {
                    ativar_carga_aperiodica(sim, i, abs, 1);
                }
            }
        }
    }

    /* 2) Periodos dos servidores (depois das chegadas de carga aperi.). */
    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (t->rejeitada || !eh_servidor(t)) continue;
        if (t->periodo <= 0) continue;

        while (t->proxima_ativ <= sim->tick) {
            iniciar_periodo_servidor(sim, i);
            t->proxima_ativ += t->periodo;
        }
    }
}

static void tratar_deadline(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (t->rejeitada || eh_servidor(t)) continue;
        if (t->prazo <= 0) continue;
        if (t->estado == TASK_INATIVO || t->estado == TASK_FINALIZADO) continue;
        if (t->restante <= 0) continue;

        /*
         * Os ticks 0..deadline_abs-1 formam o intervalo [ativacao, deadline):
         * se no inicio do tick `deadline_abs` ainda ha trabalho restante, o
         * prazo expirou exatamente agora.
         */
        if (!t->perdeu_prazo && sim->tick >= t->deadline_abs) {
            registrar_evento(sim, sim->tick, i, t->cpu, EVT_DEADLINE);
            t->perdeu_prazo = 1;
        }
    }
}

/*---------- eventos de sincronizacao (mutex, E/S, mensagens) ----------*/

/*
 * As acoes de `lista_eventos` sao processadas no inicio de cada tick para as
 * tarefas prontas/executando cujo tempo executado (`corrido`) ja alcancou o
 * instante da acao. Processar no inicio do tick seguinte ao da execucao e
 * equivalente a processar no fim do tick executado, com a vantagem de que a
 * CPU liberada por um bloqueio e reaproveitada no mesmo tick pelo
 * escalonador (nenhuma CPU fica ociosa com tarefas prontas).
 *
 * Filas de espera de mutex/canal nao sao estruturas separadas: uma tarefa
 * espera o recurso R se estiver BLOQUEADA com bloq_motivo/bloq_recurso
 * apontando para R. Assim o estado fica inteiro no TCB (requisito 1.3) e o
 * undo restaura as esperas automaticamente.
 */

static void processar_acoes(Simulador* sim, int idx, int tick_evt, int finalizando);

/* Retira a tarefa da CPU (e do servidor que a atendia, se houver). */
static void liberar_cpu_de(Simulador* sim, int idx) {
    TaskControlBlock* t = &sim->tarefas[idx];
    for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++)
        if (sim->cpu_tarefa[c] == idx) sim->cpu_tarefa[c] = -1;

    if (t->servidor_dono >= 0) {
        TaskControlBlock* s = &sim->tarefas[t->servidor_dono];
        if (s->atendendo == idx) s->atendendo = -1;
        if (s->estado == TASK_EXECUTANDO) {
            /* o estado real do servidor e recalculado por atualizar_servidor */
            s->estado = TASK_INATIVO;
            s->cpu = -1;
        }
        t->servidor_dono = -1;
    }
    t->cpu = -1;
    t->quantum_cont = 0;
}

static void bloquear_tarefa(Simulador* sim, int idx, MotivoBloqueio motivo,
                            int recurso, int ate, int tick_evt) {
    TaskControlBlock* t = &sim->tarefas[idx];
    liberar_cpu_de(sim, idx);
    fila_remover(sim, idx); // carga aperiodica que estava na fila global
    t->estado = TASK_BLOQUEADO;
    t->bloq_motivo = motivo;
    t->bloq_recurso = recurso;
    t->bloq_ate = ate;
    t->bloq_desde = tick_evt;
    registrar_evento_rec(sim, tick_evt, idx, EVT_BLOQUEIO, recurso);
}

static void desbloquear_tarefa(Simulador* sim, int idx, int tick_evt) {
    TaskControlBlock* t = &sim->tarefas[idx];
    t->estado = TASK_PRONTO;
    t->bloq_motivo = BLOQ_NENHUM;
    t->bloq_recurso = -1;
    t->tempo_fila = tick_evt;
    if (eh_carga_aperiodica(t)) fila_enfileirar(sim, idx);
    registrar_evento(sim, tick_evt, idx, -1, EVT_DESBLOQUEIO);
}

/*
 * Ordem de atendimento das tarefas que esperam o mesmo recurso: tarefas
 * periodicas pela prioridade do algoritmo atual (reduz inversao de
 * prioridade), depois cargas aperiodicas; empates por ordem de chegada.
 */
static int espera_antes(const Simulador* sim, int a, int b) {
    const TaskControlBlock* ta = &sim->tarefas[a];
    const TaskControlBlock* tb = &sim->tarefas[b];
    int la = eh_carga_aperiodica(ta), lb = eh_carga_aperiodica(tb);
    if (la != lb) return !la;
    if (!la) {
        int r = sim->operacoes.algoritmo_compara_prioridade(ta, tb);
        if (r != -1) return r;
    }
    if (ta->bloq_desde != tb->bloq_desde) return ta->bloq_desde < tb->bloq_desde;
    return a < b;
}

/* Proxima tarefa a ser acordada entre as que esperam (motivo, recurso). */
static int escolher_esperando(const Simulador* sim, MotivoBloqueio motivo,
                              int recurso) {
    int melhor = -1;
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        const TaskControlBlock* t = &sim->tarefas[i];
        if (t->estado != TASK_BLOQUEADO || t->bloq_motivo != motivo ||
            t->bloq_recurso != recurso) continue;
        if (melhor == -1 || espera_antes(sim, i, melhor)) melhor = i;
    }
    return melhor;
}

/* Libera o mutex e o entrega diretamente a proxima tarefa da espera. */
static void liberar_mutex(Simulador* sim, int m, int idx, int tick_evt) {
    sim->mutex_dono[m] = -1;
    registrar_evento_rec(sim, tick_evt, idx, EVT_MUTEX_UNLOCK, m);

    int prox = escolher_esperando(sim, BLOQ_MUTEX, m);
    if (prox < 0) return;

    sim->mutex_dono[m] = prox;
    sim->tarefas[prox].prox_acao++; // o pedido de lock foi atendido
    desbloquear_tarefa(sim, prox, tick_evt);
    registrar_evento_rec(sim, tick_evt, prox, EVT_MUTEX_LOCK, m);
    processar_acoes(sim, prox, tick_evt, 0);
}

/* Entrega mensagens pendentes do canal `c` as tarefas que esperam por ele. */
static void entregar_mensagens(Simulador* sim, int c, int tick_evt) {
    while (sim->canal_msgs[c] > 0) {
        int prox = escolher_esperando(sim, BLOQ_RECEBE, c);
        if (prox < 0) return;
        sim->canal_msgs[c]--;
        sim->tarefas[prox].prox_acao++;
        desbloquear_tarefa(sim, prox, tick_evt);
        registrar_evento_rec(sim, tick_evt, prox, EVT_RECEBIMENTO, c);
        processar_acoes(sim, prox, tick_evt, 0);
    }
}

/*
 * Executa uma acao. Retorno: 0 = concluida; 1 = concluida e a tarefa
 * suspendeu (E/S); 2 = tarefa suspensa sem concluir (mutex ocupado ou canal
 * vazio; a acao sera concluida quando a tarefa for acordada).
 */
static int executar_acao(Simulador* sim, int idx, const AcaoTarefa* a,
                         int tick_evt) {
    switch (a->tipo) {
        case ACAO_LOCK:
            if (sim->mutex_dono[a->recurso] == -1 ||
                sim->mutex_dono[a->recurso] == idx) {
                sim->mutex_dono[a->recurso] = idx;
                registrar_evento_rec(sim, tick_evt, idx, EVT_MUTEX_LOCK, a->recurso);
                return 0;
            }
            bloquear_tarefa(sim, idx, BLOQ_MUTEX, a->recurso, 0, tick_evt);
            return 2;

        case ACAO_UNLOCK:
            if (sim->mutex_dono[a->recurso] == idx)
                liberar_mutex(sim, a->recurso, idx, tick_evt);
            else
                printf("Aviso (t=%d): '%s' tentou liberar o mutex %d sem "
                       "possui-lo; acao ignorada.\n", tick_evt,
                       sim->tarefas[idx].nome, a->recurso);
            return 0;

        case ACAO_IO:
            registrar_evento(sim, tick_evt, idx, -1, EVT_IO);
            bloquear_tarefa(sim, idx, BLOQ_IO, -1, tick_evt + a->duracao, tick_evt);
            return 1;

        case ACAO_ENVIA:
            sim->canal_msgs[a->recurso]++;
            registrar_evento_rec(sim, tick_evt, idx, EVT_ENVIO, a->recurso);
            entregar_mensagens(sim, a->recurso, tick_evt);
            return 0;

        case ACAO_RECEBE:
            if (sim->canal_msgs[a->recurso] > 0) {
                sim->canal_msgs[a->recurso]--;
                registrar_evento_rec(sim, tick_evt, idx, EVT_RECEBIMENTO, a->recurso);
                return 0;
            }
            bloquear_tarefa(sim, idx, BLOQ_RECEBE, a->recurso, 0, tick_evt);
            return 2;
    }
    return 0;
}

/*
 * Processa, em ordem, as acoes cujo instante ja foi alcancado. Ao finalizar
 * a ativacao (`finalizando`), acoes que suspenderiam a tarefa sao ignoradas
 * (so podem sobrar se a duracao foi reduzida no debug).
 */
static void processar_acoes(Simulador* sim, int idx, int tick_evt, int finalizando) {
    TaskControlBlock* t = &sim->tarefas[idx];
    while (t->prox_acao < t->qtde_acoes) {
        const AcaoTarefa* a = &t->acoes[t->prox_acao];
        if (!finalizando && a->instante > t->corrido) break;
        if (finalizando && (a->tipo == ACAO_LOCK || a->tipo == ACAO_IO ||
                            a->tipo == ACAO_RECEBE)) {
            t->prox_acao++;
            continue;
        }
        int r = executar_acao(sim, idx, a, tick_evt);
        if (r != 2) t->prox_acao++;
        if (r != 0) break;
    }
}

/*
 * Fim de uma ativacao: executa as acoes restantes que nao suspendem e
 * libera mutexes que a tarefa ainda possua (evita impasse permanente por
 * uma tarefa que terminou dentro da secao critica).
 */
static void finalizar_acoes(Simulador* sim, int idx, int tick_evt) {
    processar_acoes(sim, idx, tick_evt, 1);
    for (int m = 0; m < MAX_RECURSOS; m++)
        if (sim->mutex_dono[m] == idx) liberar_mutex(sim, m, idx, tick_evt);
}

/* Fase 2: tarefas cuja E/S terminou voltam a ficar prontas. */
static void tratar_desbloqueios(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (t->estado == TASK_BLOQUEADO && t->bloq_motivo == BLOQ_IO &&
            t->bloq_ate <= sim->tick)
            desbloquear_tarefa(sim, i, sim->tick);
    }
}

/* Fase 4: acoes de sincronizacao alcancadas pelas tarefas ativas. */
static void tratar_sincronizacao(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (eh_servidor(t) || t->qtde_acoes == 0 || t->restante <= 0) continue;
        if (t->estado != TASK_PRONTO && t->estado != TASK_EXECUTANDO) continue;
        processar_acoes(sim, i, sim->tick, 0);
    }
}

/*---------- escalonamento de CPU ----------*/

/*
 * Verifica se uma entidade pode efetivamente ocupar uma CPU agora. Para
 * servidores, e preciso ter capacidade e carga disponivel.
 */
static int entidade_pode_assumir(Simulador* sim, int ent) {
    TaskControlBlock* t = &sim->tarefas[ent];
    if (!eh_servidor(t)) return 1;

    if (!t->server_ativo) return 0;
    if (t->servidor != SERV_BACKGROUND && t->capacidade <= 0) return 0;
    if (tarefa_servida_valida(sim, t)) return 1;
    return sim->prontos != NULL;
}

/*
 * Coloca a entidade `ent` na CPU `cpu`. Se for um servidor, reserva a proxima
 * tarefa aperi./espor. da fila global (se ainda nao houver uma reservada) e a
 * coloca em execucao junto com o servidor.
 *
 * Retorno: 1 = sucesso; 0 = entidade sem condicoes (estado ajustado).
 */
static int assumir_cpu(Simulador* sim, int ent, int cpu) {
    TaskControlBlock* t = &sim->tarefas[ent];

    if (eh_servidor(t)) {
        if (!t->server_ativo ||
            (t->servidor != SERV_BACKGROUND && t->capacidade <= 0)) {
            t->estado = TASK_INATIVO;
            return 0;
        }

        int a = t->atendendo;
        if (a < 0 || !tarefa_servida_valida(sim, t)) {
            a = retirar_melhor_aperiodica(sim);
            if (a < 0) {
                /* Nao ha carga para atender. */
                if (t->servidor == SERV_POLLING) {
                    t->capacidade = 0;
                    t->server_ativo = 0;
                }
                t->estado = TASK_INATIVO;
                return 0;
            }
            t->atendendo = a;
            sim->tarefas[a].servidor_dono = ent;
        }

        t->estado = TASK_EXECUTANDO;
        t->cpu = cpu;
        t->quantum_cont = 0;

        sim->tarefas[a].estado = TASK_EXECUTANDO;
        sim->tarefas[a].cpu = cpu;
        sim->tarefas[a].quantum_cont = 0;

        sim->cpu_tarefa[cpu] = a;

        if (t->servidor == SERV_ESPORADICO && !t->ss_em_burst)
            ss_abrir_burst(sim, ent);
        return 1;
    }

    t->estado = TASK_EXECUTANDO;
    t->cpu = cpu;
    t->quantum_cont = 0;
    sim->cpu_tarefa[cpu] = ent;
    return 1;
}

static void escalonar(Simulador* sim) {
    int ncpu = sim->cfg->geral.qtde_cpus;

    for (int c = 0; c < ncpu; c++) {
        if (sim->cpu_tarefa[c] != -1) continue; //ocupada

        int escolhida = -1;
        int sorteio = 0;

        for (;;) {
            atualizar_servidores(sim);

            sorteio = 0;
            int cand = escalona(sim->operacoes, sim->tarefas, sim->qtde_tarefas,
                                sim->tick, &sorteio);
            if (cand == -1) break;

            if (!entidade_pode_assumir(sim, cand)) {
                /*
                 * Servidor ficou sem carga (outra CPU consumiu a fila):
                 * marca como inativo e tenta novamente.
                 */
                sim->tarefas[cand].estado = TASK_INATIVO;
                continue;
            }

            if (!assumir_cpu(sim, cand, c)) continue;
            escolhida = cand;
            break;
        }

        if (escolhida == -1) {
            // sem tarefa pronta para esta cpu: desligar
            if (sim->cpu_ligada[c] && sim->cpu_desligada_desde[c] == -1) {
                sim->cpu_desligada_desde[c] = sim->tick;
                registrar_evento(sim, sim->tick, -1, c, EVT_DESLIGA);
            }
            sim->cpu_ligada[c] = 0;
            continue;
        }

        // ha trabalho: ligar a cpu (se tava desligada)
        if (!sim->cpu_ligada[c]) {
            sim->cpu_ligada[c] = 1;
            sim->cpu_desligada_desde[c] = -1;
        }

        if (sorteio) {
            sim->sorteio_ultimo_tick = 1;
            registrar_evento(sim, sim->tick, escolhida, c, EVT_SORTEIO);
        }
    }
}

/* Entidade escalonavel na CPU `c`: o servidor dono da carga ou a tarefa. */
static int entidade_na_cpu(const Simulador* sim, int c) {
    int cur = sim->cpu_tarefa[c];
    if (cur == -1) return -1;
    const TaskControlBlock* ct = &sim->tarefas[cur];
    return (ct->servidor_dono >= 0) ? ct->servidor_dono : cur;
}

/*
 * Preempcao por prioridade (fila global, multiprocessado). A cada passo:
 *   1. escolhe a entidade pronta mais prioritaria;
 *   2. procura, entre TODAS as CPUs, a que executa a entidade de MENOR
 *      prioridade (mesma ordem completa do escalonador, com desempates);
 *   3. preempta apenas essa CPU, e somente se a pronta for estritamente mais
 *      prioritaria (empate total favorece quem ja executa - criterio 1).
 * Percorrer as CPUs em ordem fixa desalojaria a primeira CPU "menor" e faria
 * a entidade expulsa migrar para outra CPU em cadeia, perdendo quantum e
 * invertendo os criterios de desempate.
 */
static void preemptar(Simulador* sim) {
    int ncpu = sim->cfg->geral.qtde_cpus;
    int limite = ncpu + sim->qtde_tarefas + 1; // garante terminacao

    for (int it = 0; it < limite; it++) {
        atualizar_servidores(sim);

        int sorteio = 0;
        int melhor = escalona(sim->operacoes, sim->tarefas, sim->qtde_tarefas,
                              sim->tick, &sorteio);
        if (melhor == -1) return;
        if (!entidade_pode_assumir(sim, melhor)) {
            sim->tarefas[melhor].estado = TASK_INATIVO;
            continue;
        }

        int c = -1, pior = -1;
        for (int k = 0; k < ncpu; k++) {
            if (!sim->cpu_ligada[k]) continue;
            int ent = entidade_na_cpu(sim, k);
            if (ent < 0) continue;
            if (pior == -1 ||
                escalonador_compara(sim->operacoes, &sim->tarefas[pior],
                                    &sim->tarefas[ent], sim->tick) == 1) {
                pior = ent;
                c = k;
            }
        }
        if (c == -1) return;

        if (escalonador_compara(sim->operacoes, &sim->tarefas[melhor],
                                &sim->tarefas[pior], sim->tick) != 1)
            return;

        /* desaloja a entidade atual */
        int cur = sim->cpu_tarefa[c];
        TaskControlBlock* ct = &sim->tarefas[cur];
        int ent_cur = pior;
        int qc = ct->quantum_cont;
        int tf = ct->tempo_fila;

        if (ent_cur != cur) {
            TaskControlBlock* s = &sim->tarefas[ent_cur];
            s->estado = TASK_PRONTO;
            s->cpu = -1;
            ct->estado = TASK_PRONTO;
            ct->cpu = -1;
        } else {
            ct->estado = TASK_PRONTO;
            ct->cpu = -1;
            ct->quantum_cont = 0;
            ct->tempo_fila = sim->tick;
        }
        sim->cpu_tarefa[c] = -1;

        if (!assumir_cpu(sim, melhor, c)) {
            /* fallback: restaura a entidade preemptada */
            sim->cpu_tarefa[c] = cur;
            if (ent_cur != cur) {
                sim->tarefas[ent_cur].estado = TASK_EXECUTANDO;
                sim->tarefas[ent_cur].cpu = c;
                ct->estado = TASK_EXECUTANDO;
                ct->cpu = c;
            } else {
                ct->estado = TASK_EXECUTANDO;
                ct->cpu = c;
                ct->quantum_cont = qc;
                ct->tempo_fila = tf;
            }
            continue;
        }

        if (sorteio) {
            sim->sorteio_ultimo_tick = 1;
            registrar_evento(sim, sim->tick, melhor, c, EVT_SORTEIO);
        }
    }
}

/*
 * Fase 9: o quantum de uma entidade expirou no tick anterior. Se ela voltou
 * a executar na mesma CPU (nenhuma outra disputava a CPU) nao houve troca de
 * contexto e o evento nao e registrado; caso contrario registra EVT_QUANTUM
 * no fim do tick em que o quantum acabou.
 */
static void resolver_quantum(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        int c = t->quantum_expirou_cpu;
        if (c < 0) continue;
        t->quantum_expirou_cpu = -1;
        if (eh_servidor(t)) continue; // o evento e desenhado na carga atendida

        int continuou = (t->estado == TASK_EXECUTANDO && t->cpu == c);
        if (!continuou &&
            (t->estado == TASK_PRONTO || t->estado == TASK_EXECUTANDO))
            registrar_evento(sim, sim->tick - 1, i, c, EVT_QUANTUM);
    }
}

/*---------- execucao ----------*/

/*
 * Conclui uma ocorrencia de tarefa aperi./espor. Caso seja esporadica e haja
 * ocorrencias pendentes (deadline > intervalo minimo), a proxima e ativada
 * imediatamente.
 */
static void concluir_carga(Simulador* sim, int i, int cpu) {
    TaskControlBlock* t = &sim->tarefas[i];

    finalizar_acoes(sim, i, sim->tick + 1);
    t->execucoes++;
    registrar_evento(sim, sim->tick, i, cpu, EVT_FIM);

    t->cpu = -1;
    t->servidor_dono = -1;
    t->quantum_cont = 0;
    t->restante = 0;

    if (t->tipo == TIPO_APERIODICA) {
        t->estado = TASK_FINALIZADO;
        return;
    }

    t->estado = TASK_INATIVO;

    if (t->qtde_ativ_pendentes > 0) {
        int abs = t->ativ_pendentes[0];
        for (int k = 1; k < t->qtde_ativ_pendentes; k++)
            t->ativ_pendentes[k - 1] = t->ativ_pendentes[k];
        t->qtde_ativ_pendentes--;
        ativar_carga_aperiodica(sim, i, abs, 0);
    }
}

static void executar_um_tick(Simulador* sim) {
    int quantum = sim->cfg->geral.quantum;

    for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++) {
        if (!sim->cpu_ligada[c]) continue;
        int cur = sim->cpu_tarefa[c];
        if (cur == -1) continue;

        TaskControlBlock* t = &sim->tarefas[cur];

        /*----- tarefa aperi./espor. sendo atendida por um servidor -----*/
        if (t->servidor_dono >= 0) {
            int s_idx = t->servidor_dono;
            TaskControlBlock* s = &sim->tarefas[s_idx];

            t->restante--;
            t->corrido++;
            t->quantum_cont++;
            t->ultimo_tick_exec = sim->tick;
            s->ultimo_tick_exec = sim->tick;

            if (s->servidor != SERV_BACKGROUND) {
                s->capacidade--;
                if (s->capacidade < 0) s->capacidade = 0;
            }
            if (s->servidor == SERV_ESPORADICO && s->ss_em_burst)
                s->ss_burst_consumido++;

            /* a carga terminou neste tick? */
            if (t->restante <= 0) {
                sim->cpu_tarefa[c] = -1;
                s->atendendo = -1;
                s->cpu = -1;

                concluir_carga(sim, cur, c);

                if (s->servidor == SERV_ESPORADICO) {
                    int tem = servidor_tem_trabalho(sim, s_idx);
                    if (!tem || s->capacidade <= 0)
                        ss_fechar_burst(sim, s_idx);
                    s->estado = (s->capacidade > 0 && tem)
                                ? TASK_PRONTO : TASK_INATIVO;
                } else if (s->servidor == SERV_POLLING) {
                    if (sim->prontos == NULL) {
                        s->capacidade = 0;
                        s->server_ativo = 0;
                        s->estado = TASK_INATIVO;
                    } else {
                        s->estado = TASK_PRONTO;
                    }
                } else if (s->servidor == SERV_DEFERRABLE) {
                    s->estado = (s->capacidade > 0 && sim->prontos != NULL)
                                ? TASK_PRONTO : TASK_INATIVO;
                } else {
                    s->estado = (sim->prontos != NULL) ? TASK_PRONTO : TASK_INATIVO;
                }
                continue;
            }

            /* a capacidade do servidor acabou? devolve a carga a fila */
            if (s->servidor != SERV_BACKGROUND && s->capacidade <= 0) {
                t->estado = TASK_PRONTO;
                t->cpu = -1;
                t->servidor_dono = -1;
                t->tempo_fila = sim->tick;
                fila_enfileirar(sim, cur);

                s->atendendo = -1;
                s->cpu = -1;
                s->estado = TASK_INATIVO;
                sim->cpu_tarefa[c] = -1;

                if (s->servidor == SERV_ESPORADICO)
                    ss_fechar_burst(sim, s_idx);
                continue;
            }

            /*
             * O quantum do tempo compartilhado tambem vale para a carga
             * executada por um servidor: apos `quantum` ticks o servidor e
             * preemptado, mas a tarefa continua reservada a ele e a
             * capacidade consumida nao e devolvida.
             */
            if (t->quantum_cont >= quantum) {
                t->estado = TASK_PRONTO;
                t->cpu = -1;
                t->quantum_cont = 0;
                s->estado = TASK_PRONTO;
                s->cpu = -1;
                /* fim da fila: permite o rodizio entre servidores no FCFS */
                s->tempo_fila = sim->tick;
                sim->cpu_tarefa[c] = -1;
                /* EVT_QUANTUM so se outra entidade assumir (resolver_quantum) */
                t->quantum_expirou_cpu = c;
                s->quantum_expirou_cpu = c;
                continue;
            }

            continue;
        }

        /*----- tarefa periodica executando diretamente -----*/
        t->restante--;
        t->corrido++;
        t->quantum_cont++;
        t->ultimo_tick_exec = sim->tick;

        // a tarefa terminou sua duracao neste tick?
        if (t->restante <= 0) {
            finalizar_acoes(sim, cur, sim->tick + 1);
            t->execucoes++;
            registrar_evento(sim, sim->tick, cur, c, EVT_FIM);
            sim->cpu_tarefa[c] = -1;
            t->cpu = -1;
            t->quantum_cont = 0;

            if (t->execucoes >= MAX_EXECUCOES) {
                t->estado = TASK_FINALIZADO;
            } else {
                t->estado = TASK_INATIVO;
            }
            continue;
        }

        /*
         * preempcao por tempo (quantum): o quantum expirou e a tarefa ainda
         * tem trabalho a fazer, entao ela volta para a fila de prontos. Isso
         * vale para QUALQUER algoritmo: e o "tempo compartilhado" do sistema.
         * Para a carga atendida por servidores, a preempcao por quantum e
         * tratada no bloco anterior (o servidor tambem e preemptado, mas a
         * capacidade nao e devolvida).
         */
        if (t->quantum_cont >= quantum) {
            t->estado = TASK_PRONTO;
            t->cpu = -1;
            t->quantum_cont = 0;
            t->tempo_fila = sim->tick; // fim da fila (importante p/ FCFS/RR)
            sim->cpu_tarefa[c] = -1;
            /* EVT_QUANTUM so se outra entidade assumir (resolver_quantum) */
            t->quantum_expirou_cpu = c;
        }
    }
}

/*---------- historico / snapshots ----------*/

static void reconstruir_fila(Simulador* sim) {
    fila_limpar(sim);

    int n = sim->qtde_tarefas;
    int* ordem = (int*)malloc((n > 0 ? n : 1) * sizeof(int));
    if (!ordem) return;
    int q = 0;

    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &sim->tarefas[i];
        if (t->rejeitada) continue;
        if (!eh_carga_aperiodica(t)) continue;
        if (t->estado != TASK_PRONTO) continue;
        if (t->servidor_dono >= 0) continue; // preemptada dentro de um servidor
        ordem[q++] = i;
    }

    for (int i = 1; i < q; i++) {
        int chave = ordem[i];
        int j = i - 1;
        while (j >= 0) {
            TaskControlBlock* a = &sim->tarefas[ordem[j]];
            TaskControlBlock* b = &sim->tarefas[chave];
            int maior = 0;
            if (a->tempo_fila != b->tempo_fila) {
                maior = a->tempo_fila > b->tempo_fila;
            } else if (a->id != b->id) {
                maior = a->id > b->id;
            } else {
                const char* pa = a->nome;
                const char* pb = b->nome;
                int ci = 0;
                while (*pa && *pb) {
                    int ca = toupper((unsigned char)*pa);
                    int cb = toupper((unsigned char)*pb);
                    if (ca != cb) { ci = (ca > cb) ? 1 : -1; break; }
                    pa++; pb++;
                }
                if (ci == 0 && *pa != *pb) ci = (*pa == '\0') ? -1 : 1;
                maior = ci > 0;
            }
            if (!maior) break;
            ordem[j + 1] = ordem[j];
            j--;
        }
        ordem[j + 1] = chave;
    }

    for (int k = 0; k < q; k++) fila_enfileirar(sim, ordem[k]);
    free(ordem);
}

static void liberar_snapshot(SnapshotSistema* s) {
    if (!s) return;
    free(s->snapshots);
    free(s->cpu_tarefa);
    free(s->cpu_ligada);
    free(s->cpu_desligada_desde);
    free(s);
}

/* Seleciona as funcoes do algoritmo configurado (RM, EDF ou FCFS). */
static void configurar_operacoes(Simulador* sim) {
    const char* alg = sim->cfg->geral.algoritmo;
    if (strcmp(alg, "EDF") == 0) {
        sim->operacoes.nome = "EDF";
        sim->operacoes.algoritmo_compara_prioridade = compara_prioridadeEDF;
    } else if (strcmp(alg, "FCFS") == 0) {
        sim->operacoes.nome = "FCFS";
        sim->operacoes.algoritmo_compara_prioridade = compara_prioridadeFCFS;
    } else {
        // RM e tambem o fallback defensivo (o parser ja valida o algoritmo)
        sim->operacoes.nome = "RM";
        sim->operacoes.algoritmo_compara_prioridade = compara_prioridadeRM;
    }
}

/*
 * Redimensiona os vetores por CPU. CPUs novas comecam livres e ligadas.
 * Nao trata tarefas em CPUs removidas (responsabilidade do chamador).
 */
static void realocar_cpus(Simulador* sim, int novo) {
    int antigo = sim->cfg->geral.qtde_cpus;
    int* a = (int*)realloc(sim->cpu_tarefa, novo * sizeof(int));
    if (!a) falha_memoria();
    sim->cpu_tarefa = a;
    int* b = (int*)realloc(sim->cpu_ligada, novo * sizeof(int));
    if (!b) falha_memoria();
    sim->cpu_ligada = b;
    int* d = (int*)realloc(sim->cpu_desligada_desde, novo * sizeof(int));
    if (!d) falha_memoria();
    sim->cpu_desligada_desde = d;
    for (int c = antigo; c < novo; c++) {
        sim->cpu_tarefa[c] = -1;
        sim->cpu_ligada[c] = 1;
        sim->cpu_desligada_desde[c] = -1;
    }
    sim->cfg->geral.qtde_cpus = novo;
}

/* Copia o estado atual completo do simulador. */
static SnapshotSistema* criar_snapshot(const Simulador* sim) {
    int ncpu = sim->cfg->geral.qtde_cpus;
    SnapshotSistema* s = (SnapshotSistema*)calloc(1, sizeof(SnapshotSistema));
    if (!s) falha_memoria();
    s->tick = sim->tick;
    s->qtde_tarefas = sim->qtde_tarefas;
    s->qtde_eventos = sim->qtde_eventos;
    s->qtde_historico = sim->qtde_historico;
    s->acabou = sim->acabou;
    s->geral = sim->cfg->geral;
    memcpy(s->mutex_dono, sim->mutex_dono, sizeof(s->mutex_dono));
    memcpy(s->canal_msgs, sim->canal_msgs, sizeof(s->canal_msgs));
    s->prontos = NULL; /* a fila e reconstruida a partir dos TCBs no undo */
    s->snapshots = (SnapshotTarefa*)malloc(
        (sim->qtde_tarefas > 0 ? sim->qtde_tarefas : 1) * sizeof(SnapshotTarefa));
    s->cpu_tarefa = (int*)malloc(ncpu * sizeof(int));
    s->cpu_ligada = (int*)malloc(ncpu * sizeof(int));
    s->cpu_desligada_desde = (int*)malloc(ncpu * sizeof(int));
    if (!s->snapshots || !s->cpu_tarefa || !s->cpu_ligada ||
        !s->cpu_desligada_desde) {
        liberar_snapshot(s);
        falha_memoria();
    }

    for (int i = 0; i < sim->qtde_tarefas; i++)
        s->snapshots[i].tcb = sim->tarefas[i];
    for (int c = 0; c < ncpu; c++) {
        s->cpu_tarefa[c] = sim->cpu_tarefa[c];
        s->cpu_ligada[c] = sim->cpu_ligada[c];
        s->cpu_desligada_desde[c] = sim->cpu_desligada_desde[c];
    }
    return s;
}

/* Empilha um snapshot em um dos historicos (vetor dinamico). */
static void empilhar_snapshot(SnapshotSistema*** vet, int* qtde, int* cap,
                              SnapshotSistema* s) {
    if (*qtde >= *cap) {
        int ncap = *cap ? *cap * 2 : 64;
        SnapshotSistema** novo = (SnapshotSistema**)realloc(*vet,
            ncap * sizeof(SnapshotSistema*));
        if (!novo) falha_memoria();
        for (int k = *cap; k < ncap; k++) novo[k] = NULL;
        *vet = novo;
        *cap = ncap;
    }
    (*vet)[(*qtde)++] = s;
}

/* Snapshot visual da fatia [t, t+1), ja escalonada (usado pelo Gantt). */
static void salvar_snapshot_visual(Simulador* sim) {
    empilhar_snapshot(&sim->historico, &sim->qtde_historico,
                      &sim->cap_historico, criar_snapshot(sim));
}

/* Snapshot de undo: estado no inicio do tick, antes de qualquer fase. */
static void salvar_snapshot_undo(Simulador* sim) {
    empilhar_snapshot(&sim->undo, &sim->qtde_undo, &sim->cap_undo,
                      criar_snapshot(sim));
}

/*
 * Restaura um snapshot de undo: o simulador volta exatamente ao estado em
 * que estava no prompt "[tick t] >" antes de avancar. Eventos e fatias do
 * Gantt gerados depois disso sao descartados.
 */
static void restaurar_snapshot(Simulador* sim, SnapshotSistema* s) {
    sim->tick = s->tick;

    /* tarefas incluidas depois do snapshot deixam de existir */
    for (int i = s->qtde_tarefas; i < sim->qtde_tarefas; i++) {
        reter_memoria(sim, sim->tarefas[i].ocorrencias);
        reter_memoria(sim, sim->tarefas[i].acoes);
    }
    sim->qtde_tarefas = s->qtde_tarefas;
    for (int i = 0; i < sim->qtde_tarefas; i++)
        sim->tarefas[i] = s->snapshots[i].tcb;

    /* parametros gerais (podem ter sido alterados no debug) */
    if (s->geral.qtde_cpus != sim->cfg->geral.qtde_cpus)
        realocar_cpus(sim, s->geral.qtde_cpus);
    sim->cfg->geral = s->geral;
    configurar_operacoes(sim);

    for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++) {
        sim->cpu_tarefa[c] = s->cpu_tarefa[c];
        sim->cpu_ligada[c] = s->cpu_ligada[c];
        sim->cpu_desligada_desde[c] = s->cpu_desligada_desde[c];
    }
    memcpy(sim->mutex_dono, s->mutex_dono, sizeof(sim->mutex_dono));
    memcpy(sim->canal_msgs, s->canal_msgs, sizeof(sim->canal_msgs));

    sim->qtde_eventos = s->qtde_eventos;
    sim->acabou = s->acabou;

    /* descarta as fatias visuais posteriores ao instante restaurado */
    for (int h = s->qtde_historico; h < sim->qtde_historico; h++) {
        liberar_snapshot(sim->historico[h]);
        sim->historico[h] = NULL;
    }
    sim->qtde_historico = s->qtde_historico;

    reconstruir_fila(sim);
}

/*---------- fim da simulacao ----------*/

static int tarefa_concluiu(const TaskControlBlock* t) {
    if (t->rejeitada) return 1;
    if (eh_servidor(t)) return 1; // servidores sao infraestrutura
    /* o usuario pode encerrar uma tarefa manualmente no modo debug */
    if (t->estado == TASK_FINALIZADO) return 1;

    switch (t->tipo) {
        case TIPO_APERIODICA:
            return t->execucoes >= 1;
        case TIPO_ESPORADICA:
            if (t->execucoes < t->qtde_ocorrencias) return 0;
            if (t->qtde_ativ_pendentes > 0) return 0;
            return 1;
        default:
            return t->execucoes >= MAX_EXECUCOES;
    }
}

static int acabou(Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++)
        if (!tarefa_concluiu(&sim->tarefas[i])) return 0;

    if (sim->prontos != NULL) return 0;

    for (int i = 0; i < sim->qtde_tarefas; i++) {
        const TaskControlBlock* s = &sim->tarefas[i];
        if (eh_servidor(s) && s->atendendo >= 0 &&
            sim->tarefas[s->atendendo].restante > 0)
            return 0;
    }
    return 1;
}

/*
 * Impasse (deadlock): todas as tarefas que ainda nao concluiram estao
 * suspensas esperando mutex ou mensagem, e nenhuma outra pode executar ou
 * ser ativada para libera-las. Nesse caso a simulacao nunca terminaria.
 */
static int detectar_impasse(const Simulador* sim) {
    int esperando = 0;
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        const TaskControlBlock* t = &sim->tarefas[i];
        if (tarefa_concluiu(t)) continue;
        if (t->estado == TASK_BLOQUEADO &&
            (t->bloq_motivo == BLOQ_MUTEX || t->bloq_motivo == BLOQ_RECEBE)) {
            esperando++;
            continue;
        }
        return 0; // ha quem ainda possa progredir
    }
    return esperando > 0;
}

static void relatar_impasse(const Simulador* sim) {
    printf("\nIMPASSE (deadlock) detectado no tick %d: nenhuma tarefa pode "
           "progredir.\n", sim->tick);
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        const TaskControlBlock* t = &sim->tarefas[i];
        if (t->estado != TASK_BLOQUEADO) continue;
        if (t->bloq_motivo == BLOQ_MUTEX) {
            int d = sim->mutex_dono[t->bloq_recurso];
            printf("  '%s' aguarda o mutex %d (dono: %s)\n", t->nome,
                   t->bloq_recurso, d >= 0 ? sim->tarefas[d].nome : "-");
        } else if (t->bloq_motivo == BLOQ_RECEBE) {
            printf("  '%s' aguarda mensagem no canal %d (vazio)\n", t->nome,
                   t->bloq_recurso);
        }
    }
}

static void avancar_tick(Simulador* sim) {
    /* undo: estado exato do prompt atual, antes de qualquer fase do tick */
    if (sim->guardar_undo) salvar_snapshot_undo(sim);

    /*
     * Os sorteios de cada tick dependem so da semente e do tick: apos um
     * 'prev', avancar novamente reproduz exatamente o mesmo historico.
     */
    srand(sim->semente + (unsigned int)sim->tick);

    sim->sorteio_ultimo_tick = 0;

    tratar_reabastecimentos(sim);

    tratar_desbloqueios(sim);

    tratar_ativacoes(sim);

    tratar_sincronizacao(sim);

    atualizar_servidores(sim);

    tratar_deadline(sim);

    escalonar(sim);

    preemptar(sim);

    resolver_quantum(sim);

    salvar_snapshot_visual(sim);

    executar_um_tick(sim);
    sim->tick++;

    if (acabou(sim)) {
        sim->acabou = 1;
    } else if (detectar_impasse(sim)) {
        relatar_impasse(sim);
        sim->acabou = 1;
    }
}

/*---------- interface publica ----------*/

/* Copia um vetor de `n` elementos de `tam` bytes (NULL se n == 0). */
static void* duplicar_vetor(const void* src, int n, size_t tam) {
    if (!src || n <= 0) return NULL;
    void* p = malloc((size_t)n * tam);
    if (!p) falha_memoria();
    memcpy(p, src, (size_t)n * tam);
    return p;
}

/*
 * Copia a configuracao de uma tarefa para o simulador e zera o estado de
 * simulacao. As listas (ocorrencias e acoes) sao duplicadas para que o
 * simulador seja dono do seu proprio estado; os snapshots compartilham
 * essas listas (elas nunca sao alteradas durante a simulacao).
 */
static void inicializar_tarefa(TaskControlBlock* t, const TaskControlBlock* src) {
    *t = *src;
    t->ocorrencias = (int*)duplicar_vetor(src->ocorrencias,
                                          src->qtde_ocorrencias, sizeof(int));
    t->acoes = (AcaoTarefa*)duplicar_vetor(src->acoes, src->qtde_acoes,
                                           sizeof(AcaoTarefa));

    t->estado = TASK_INATIVO;
    t->cpu = -1;
    t->execucoes = 0;
    t->ativacoes = 0;
    t->proxima_ativ = t->ingresso;
    t->restante = 0;
    t->deadline_abs = -1;
    t->ativacao_abs = 0;
    t->corrido = 0;
    t->perdeu_prazo = 0;
    t->quantum_cont = 0;
    t->tempo_fila = t->ingresso;
    t->ocorrencias_processadas = 0;
    t->qtde_ativ_pendentes = 0;
    t->capacidade = t->duracao;
    t->capacidade_max = t->duracao;
    t->server_ativo = 0;
    t->atendendo = -1;
    t->servidor_dono = -1;
    t->ss_em_burst = 0;
    t->ss_burst_inicio = 0;
    t->ss_burst_consumido = 0;
    t->qtde_ss_rep = 0;
    t->prox_acao = 0;
    t->bloq_motivo = BLOQ_NENHUM;
    t->bloq_recurso = -1;
    t->bloq_ate = 0;
    t->bloq_desde = 0;
    t->ultimo_tick_exec = TICK_NUNCA;
    t->quantum_expirou_cpu = -1;
}

int simulador_iniciar(Simulador* sim, Configuracao* cfg) {
    //zerando struct
    memset(sim, 0, sizeof(Simulador));

    sim->cfg = cfg;
    sim->arquivo_gantt = "gantt.svg";

    /*
     * Requisito 3 do projeto B: somente as tarefas aceitas pelo teste de
     * escalonabilidade entram no sistema. As rejeitadas permanecem apenas em
     * `cfg` (para o relatorio) e nao aparecem no Gantt.
     */
    sim->cap_tarefas = cfg->qtde_tarefas > 0 ? cfg->qtde_tarefas : 1;
    sim->tarefas = (TaskControlBlock*)malloc(
        sim->cap_tarefas * sizeof(TaskControlBlock));
    if (!sim->tarefas) falha_memoria();

    sim->qtde_tarefas = 0;
    for (int i = 0; i < cfg->qtde_tarefas; i++) {
        if (cfg->tarefas[i].rejeitada) continue;
        inicializar_tarefa(&sim->tarefas[sim->qtde_tarefas++], &cfg->tarefas[i]);
    }

    // inicializa cpus
    int cpus = cfg->geral.qtde_cpus;
    sim->cpu_tarefa = (int*)malloc(cpus * sizeof(int));
    sim->cpu_ligada = (int*)malloc(cpus * sizeof(int));
    sim->cpu_desligada_desde = (int*)malloc(cpus * sizeof(int));
    if (!sim->cpu_tarefa || !sim->cpu_ligada || !sim->cpu_desligada_desde)
        falha_memoria();
    for (int c = 0; c < cpus; c++) {
        sim->cpu_tarefa[c] = -1;
        sim->cpu_ligada[c] = 1;
        sim->cpu_desligada_desde[c] = -1;
    }

    for (int m = 0; m < MAX_RECURSOS; m++) {
        sim->mutex_dono[m] = -1;
        sim->canal_msgs[m] = 0;
    }

    sim->prontos = NULL;
    sim->historico = NULL;
    sim->qtde_historico = 0;
    sim->cap_historico = 0;

    configurar_operacoes(sim);

    sim->semente = (unsigned int)time(NULL);
    return 0;
}

static void relatar_cpus_desligadas(const Simulador* sim) {
    int ncpu = sim->cfg->geral.qtde_cpus;
    for (int c = 0; c < ncpu; c++) {
        int inicio = -1;
        int total = 0;
        printf("CPU %d ficou desligada nos ticks: ", c);
        int tem_periodo = 0;
        for (int h = 0; h < sim->qtde_historico; h++) {
            const SnapshotSistema* s = sim->historico[h];
            /* a CPU pode nao existir em fatias antigas (CPUs alteradas no debug) */
            int ligada = (c < s->geral.qtde_cpus) ? s->cpu_ligada[c] : 1;
            if (ligada) {
                if (inicio != -1) {
                    int fim = s->tick;
                    printf("%s[%d..%d]", tem_periodo ? " " : "", inicio, fim - 1);
                    total += fim - inicio;
                    inicio = -1;
                    tem_periodo = 1;
                }
            } else {
                if (inicio == -1) inicio = s->tick;
            }
        }
        if (inicio != -1) {
            int fim = sim->tick;
            printf("%s[%d..%d]", tem_periodo ? " " : "", inicio, fim - 1);
            total += fim - inicio;
        }
        if (total == 0) printf("nunca desligada");
        else printf(" (%d ticks)", total);
        printf("\n");
    }
}

/* Conta quantas vezes a tarefa perdeu prazo (marcadores EVT_DEADLINE). */
static int contar_perdas_prazo(const Simulador* sim, int idx) {
    int q = 0;
    for (int e = 0; e < sim->qtde_eventos; e++)
        if (sim->eventos[e].tipo == EVT_DEADLINE &&
            sim->eventos[e].id_tarefa == idx) q++;
    return q;
}

static void relatar_resultado_final(const Simulador* sim) {
    printf("\n=== Resultado final por tarefa ===\n");
    /*
     * As rejeitadas nao entraram na simulacao (ficam apenas em cfg). As
     * aceitas aparecem no simulador na mesma ordem da configuracao, seguidas
     * das incluidas no debug; o laco intercala as duas listas nessa ordem.
     */
    int j = 0;
    for (int k = 0; k < sim->cfg->qtde_tarefas || j < sim->qtde_tarefas; k++) {
        if (k < sim->cfg->qtde_tarefas && sim->cfg->tarefas[k].rejeitada) {
            const TaskControlBlock* t = &sim->cfg->tarefas[k];
            printf("  '%s' (%s): REJEITADA - %s\n", t->nome,
                   escalonabilidade_nome_tipo(t), t->motivo_rejeicao);
            continue;
        }
        if (j >= sim->qtde_tarefas) continue;
        int i = j++;
        const TaskControlBlock* t = &sim->tarefas[i];
        if (eh_servidor(t)) {
            printf("  '%s' (%s): %d periodo(s), capacidade %d/%d, "
                   "atendimentos concluidos (ver Gantt)\n",
                   t->nome, escalonabilidade_nome_tipo(t), t->ativacoes,
                   t->capacidade, t->capacidade_max);
            continue;
        }
        int execs = (t->tipo == TIPO_PERIODICA) ? MAX_EXECUCOES
                   : (t->tipo == TIPO_APERIODICA) ? 1
                   : t->qtde_ocorrencias;
        printf("  '%s' (%s): %d/%d ativacao(oes) concluida(s), "
               "%d prazo(s) perdido(s)\n",
               t->nome, escalonabilidade_nome_tipo(t), t->execucoes, execs,
               contar_perdas_prazo(sim, i));
    }
}

void simulador_executar_completo(Simulador* sim) {
    while (!sim->acabou) {
        avancar_tick(sim);
        if (sim->tick > MAX_TICKS) {
            printf("Aviso: limite de %d ticks atingido; a simulacao foi "
                   "interrompida.\n", MAX_TICKS);
            break;
        }
    }
    printf("\n=== Resultado final da simulacao (modo completo) ===\n");
    relatar_cpus_desligadas(sim);
    relatar_resultado_final(sim);

    if (gantt_exportar_svg(sim, sim->arquivo_gantt) == 0)
        printf("Grafico de Gantt exportado para '%s'.\n", sim->arquivo_gantt);
    else
        printf("Erro ao gerar o arquivo '%s'.\n", sim->arquivo_gantt);
}

/*---------- modo debug ----------*/

static int buscar_tarefa(const Simulador* sim, const char* arg) {
    for (int i = 0; i < sim->qtde_tarefas; i++)
        if (nomes_iguais_ci(sim->tarefas[i].nome, arg)) return i;

    if (eh_inteiro_str(arg)) {
        int id = atoi(arg);
        for (int i = 0; i < sim->qtde_tarefas; i++)
            if (sim->tarefas[i].id == id) return i;
    }
    return -1;
}

/* Mensagem para tarefa inexistente, distinguindo as rejeitadas no teste. */
static void avisar_nao_encontrada(const Simulador* sim, const char* arg) {
    for (int i = 0; i < sim->cfg->qtde_tarefas; i++) {
        const TaskControlBlock* t = &sim->cfg->tarefas[i];
        if (t->rejeitada && nomes_iguais_ci(t->nome, arg)) {
            printf("A tarefa '%s' foi rejeitada pelo teste de escalabilidade "
                   "(%s) e nao participa da simulacao. Ajuste a configuracao "
                   "ou inclua uma nova tarefa com 'adicionar'.\n",
                   t->nome, t->motivo_rejeicao);
            return;
        }
    }
    printf("Tarefa '%s' nao encontrada.\n", arg);
}

static const char* estado_str(EstadoTarefa e) {
    switch (e) {
        case TASK_PRONTO:     return "PRONTO";
        case TASK_EXECUTANDO: return "EXECUTANDO";
        case TASK_BLOQUEADO:  return "BLOQUEADO";
        case TASK_FINALIZADO: return "FINALIZADO";
        default:              return "INATIVO";
    }
}

/* Descricao do motivo do bloqueio (para status/info). */
static const char* motivo_str(const TaskControlBlock* t) {
    static char buf[64];
    switch (t->bloq_motivo) {
        case BLOQ_MUTEX:  snprintf(buf, sizeof(buf), "aguarda mutex %d", t->bloq_recurso); break;
        case BLOQ_IO:     snprintf(buf, sizeof(buf), "E/S ate t=%d", t->bloq_ate); break;
        case BLOQ_RECEBE: snprintf(buf, sizeof(buf), "aguarda mensagem no canal %d", t->bloq_recurso); break;
        default:          snprintf(buf, sizeof(buf), "bloqueio manual"); break;
    }
    return buf;
}

/* Recursos de sincronizacao atualmente em uso (status). */
static void debug_recursos(const Simulador* sim) {
    int algum = 0;
    for (int m = 0; m < MAX_RECURSOS; m++) {
        if (sim->mutex_dono[m] < 0) continue;
        if (!algum) printf("Recursos:");
        printf(" mutex%d=%s", m, sim->tarefas[sim->mutex_dono[m]].nome);
        algum = 1;
    }
    for (int c = 0; c < MAX_RECURSOS; c++) {
        if (sim->canal_msgs[c] <= 0) continue;
        if (!algum) printf("Recursos:");
        printf(" canal%d=%d msg(s)", c, sim->canal_msgs[c]);
        algum = 1;
    }
    if (algum) printf("\n");
}

static void debug_status(const Simulador* sim) {
    for (int i = 0; i < sim->qtde_tarefas; i++) {
        const TaskControlBlock* t = &sim->tarefas[i];
        if (t->rejeitada) {
            printf("'%s' [REJEITADA] %s\n", t->nome, t->motivo_rejeicao);
            continue;
        }
        printf("'%s' [%s] estado=%s cpu=%d execucoes=%d restante=%d "
               "prazo_abs=%d ativacoes=%d",
               t->nome, escalonabilidade_nome_tipo(t), estado_str(t->estado),
               t->cpu, t->execucoes, t->restante, t->deadline_abs, t->ativacoes);
        if (t->estado == TASK_BLOQUEADO)
            printf(" (%s)", motivo_str(t));
        if (eh_servidor(t))
            printf(" capacidade=%d/%d atendendo=%s",
                   t->capacidade, t->capacidade_max,
                   (t->atendendo >= 0) ? sim->tarefas[t->atendendo].nome : "-");
        printf("\n");
    }
    debug_recursos(sim);
}

static void debug_info(const Simulador* sim, int idx) {
    const TaskControlBlock* t = &sim->tarefas[idx];
    printf("Tarefa '%s': %s\n", t->nome, escalonabilidade_nome_tipo(t));
    printf("  cor=%s ingresso=%d duracao=%d periodo=%d prazo=%d\n",
           t->cor, t->ingresso, t->duracao, t->periodo, t->prazo);
    printf("  estado=%s cpu=%d execucoes=%d ativacoes=%d restante=%d\n",
           estado_str(t->estado), t->cpu, t->execucoes, t->ativacoes, t->restante);
    printf("  ativacao_abs=%d deadline_abs=%d perdeu_prazo=%d\n",
           t->ativacao_abs, t->deadline_abs, t->perdeu_prazo);
    if (t->rejeitada) printf("  REJEITADA: %s\n", t->motivo_rejeicao);
    if (t->estado == TASK_BLOQUEADO) printf("  bloqueio: %s\n", motivo_str(t));

    if (t->qtde_acoes > 0) {
        printf("  eventos (tempo de CPU da ativacao):");
        for (int k = 0; k < t->qtde_acoes; k++) {
            char d[32];
            evento_formatar_acao(&t->acoes[k], d, sizeof(d));
            printf(" %s%s", (k == t->prox_acao) ? ">" : "", d);
        }
        printf("  (corrido=%d; '>' = proximo)\n", t->corrido);
    }

    if (t->tipo == TIPO_ESPORADICA) {
        printf("  intervalo minimo=%d ocorrencias processadas=%d/%d\n",
               t->min_intervalo, t->ocorrencias_processadas, t->qtde_ocorrencias);
        printf("  ocorrencias (relativas):");
        for (int k = 0; k < t->qtde_ocorrencias; k++)
            printf(" %d", t->ocorrencias[k]);
        printf("\n  ativacoes pendentes:");
        for (int k = 0; k < t->qtde_ativ_pendentes; k++)
            printf(" %d", t->ativ_pendentes[k]);
        printf("\n");
    }
    if (eh_servidor(t)) {
        printf("  servidor: capacidade=%d/%d server_ativo=%d atendendo=%s\n",
               t->capacidade, t->capacidade_max, t->server_ativo,
               (t->atendendo >= 0) ? sim->tarefas[t->atendendo].nome : "-");
        if (t->servidor == SERV_ESPORADICO) {
            printf("  SS: burst=%d inicio=%d consumido=%d reabastecimentos:",
                   t->ss_em_burst, t->ss_burst_inicio, t->ss_burst_consumido);
            for (int k = 0; k < t->qtde_ss_rep; k++)
                printf(" (t=%d,+%d)", t->ss_rep_tick[k], t->ss_rep_qtd[k]);
            printf("\n");
        }
    }
}

/*
 * Executa o teste de escalabilidade sobre o estado ATUAL do simulador, sem
 * alterar a simulacao (aplicar_rejeicao = 0). Usado pelo comando 'teste'.
 */
static void debug_teste(const Simulador* sim) {
    int q = 0;
    for (int i = 0; i < sim->cfg->qtde_tarefas; i++) {
        if (!sim->cfg->tarefas[i].rejeitada) continue;
        if (!q) printf("Tarefas ja rejeitadas no carregamento (fora da simulacao):\n");
        printf("  '%s': %s\n", sim->cfg->tarefas[i].nome,
               sim->cfg->tarefas[i].motivo_rejeicao);
        q = 1;
    }

    ResultadoEscalonabilidade res;
    escalonabilidade_avaliar((TaskControlBlock*)sim->tarefas, sim->qtde_tarefas,
                             &sim->cfg->geral, 0, &res);
    printf("%s", res.relatorio);
}

static void debug_modificar(Simulador* sim, const char* sid, const char* campo,
                            const char* valor) {
    int idx = buscar_tarefa(sim, sid);
    if (idx < 0) {
        avisar_nao_encontrada(sim, sid);
        return;
    }
    TaskControlBlock* t = &sim->tarefas[idx];

    if (strcmp(campo, "cor") != 0 && strcmp(campo, "eventos") != 0 &&
        !eh_inteiro_str(valor)) {
        printf("Erro: '%s' nao e um valor inteiro valido para o campo '%s'.\n",
               valor, campo);
        return;
    }

    int v = atoi(valor);
    int alterou = 0;

    if (strcmp(campo, "eventos") == 0) {
        /*
         * Substitui a lista de eventos de sincronizacao. Acoes cujo instante
         * ja passou na ativacao corrente nao sao reexecutadas.
         */
        if (eh_servidor(t) || t->tipo == TIPO_ESPORADICA) {
            printf("Erro: apenas tarefas periodicas/aperiodicas possuem lista "
                   "de eventos de sincronizacao (em esporadicas a lista e de "
                   "ocorrencias e em servidores nao se aplica).\n");
            return;
        }
        if (t->estado == TASK_BLOQUEADO && t->bloq_motivo != BLOQ_MANUAL) {
            printf("Erro: '%s' esta suspensa (%s); a lista de eventos nao pode "
                   "ser trocada enquanto a acao pendente nao for concluida.\n",
                   t->nome, motivo_str(t));
            return;
        }
        AcaoTarefa* novas = NULL;
        int qtde = 0;
        char msg[256];
        const char* lista = (strcmp(valor, "-") == 0) ? "" : valor;
        if (!evento_parse_acoes(lista, t->duracao, &novas, &qtde, msg, 0)) {
            printf("Erro: %s\n", strncmp(msg, "linha 0: ", 9) == 0 ? msg + 9 : msg);
            return;
        }
        reter_memoria(sim, t->acoes); // snapshots antigos ainda usam a lista
        t->acoes = novas;
        t->qtde_acoes = qtde;
        t->prox_acao = 0;
        if (t->estado == TASK_PRONTO || t->estado == TASK_EXECUTANDO)
            while (t->prox_acao < qtde && novas[t->prox_acao].instante < t->corrido)
                t->prox_acao++;
        alterou = 1;

    } else if (strcmp(campo, "duracao") == 0) {
        if (v <= 0) {
            printf("Erro: duracao deve ser > 0.\n");
            return;
        }
        if (eh_servidor(t)) {
            if (v > t->capacidade_max) {
                printf("Aviso: a capacidade do servidor sera aumentada para %d; "
                       "isso pode tornar o sistema nao escalonavel.\n", v);
            }
            t->duracao = v;
            t->capacidade_max = v;
            if (t->capacidade > v) t->capacidade = v;
        } else {
            if ((t->estado == TASK_EXECUTANDO || t->estado == TASK_PRONTO) &&
                t->corrido > v) {
                printf("Erro: duracao (%d) menor que o tempo ja executado na "
                       "ativacao atual (%d).\n", v, t->corrido);
                return;
            }
            t->duracao = v;
            if (t->estado == TASK_EXECUTANDO || t->estado == TASK_PRONTO)
                t->restante = v - t->corrido;
        }
        alterou = 1;

    } else if (strcmp(campo, "periodo") == 0) {
        if (t->estado == TASK_EXECUTANDO ||
            (t->estado == TASK_PRONTO && t->servidor_dono >= 0)) {
            printf("Erro: nao e possivel alterar o periodo durante a execucao "
                   "da tarefa; aguarde a conclusao ou altere o estado.\n");
            return;
        }
        int antigo = t->periodo;

        if (eh_servidor(t)) {
            if (v <= 0) {
                printf("Erro: servidor deve permanecer periodico (periodo > 0).\n");
                return;
            }
            if (t->duracao > v) {
                printf("Erro: periodo (%d) menor que a capacidade do servidor "
                       "(%d).\n", v, t->duracao);
                return;
            }
            if (t->ativacoes == 0) {
                t->proxima_ativ = t->ingresso; // ainda nao comecou
            } else {
                t->proxima_ativ -= antigo;
                t->proxima_ativ += v;
            }
            t->periodo = v;
            alterou = 1;
        } else {
            TipoTarefa novo;
            if (v > 0) novo = TIPO_PERIODICA;
            else if (v == 0) novo = TIPO_APERIODICA;
            else novo = TIPO_ESPORADICA;

            if (novo == TIPO_ESPORADICA) {
                if (t->qtde_ocorrencias == 0) {
                    printf("Erro: para tornar a tarefa esporadica e necessario "
                           "informar ocorrencias no arquivo de configuracao.\n");
                    return;
                }
                for (int k = 1; k < t->qtde_ocorrencias; k++) {
                    if (t->ocorrencias[k] - t->ocorrencias[k - 1] < -v) {
                        printf("Erro: o novo intervalo minimo (%d) viola as "
                               "ocorrencias configuradas.\n", -v);
                        return;
                    }
                }
                if (t->ocorrencias_processadas > 0) {
                    printf("Erro: nao e possivel tornar esporadica uma tarefa "
                           "que ja teve ocorrencias processadas.\n");
                    return;
                }
            }
            if (novo != t->tipo && t->ativacoes > 0) {
                printf("Erro: nao e possivel mudar o tipo (periodica/"
                       "aperiodica/esporadica) de uma tarefa que ja foi "
                       "ativada.\n");
                return;
            }

            fila_remover(sim, idx);
            if (novo != t->tipo) {
                /* a tarefa ainda nao comecou: reinicia para o novo tipo */
                t->estado = TASK_INATIVO;
                t->cpu = -1;
                t->restante = 0;
                t->corrido = 0;
                t->perdeu_prazo = 0;
                t->quantum_cont = 0;
                t->execucoes = 0;
                t->ativacoes = 0;
                t->ocorrencias_processadas = 0;
                t->qtde_ativ_pendentes = 0;
            }
            t->tipo = novo;
            t->periodo = v;
            t->min_intervalo = (novo == TIPO_ESPORADICA) ? -v : 0;
            if (novo == TIPO_PERIODICA) {
                t->proxima_ativ = (t->ativacoes == 0 && t->ingresso > sim->tick)
                                  ? t->ingresso : sim->tick;
            } else if (novo == TIPO_APERIODICA) {
                t->ativacoes = 0;
                t->execucoes = 0;
                t->ocorrencias_processadas = 0;
                t->qtde_ativ_pendentes = 0;
                t->estado = TASK_INATIVO;
            }
            alterou = 1;
        }

    } else if (strcmp(campo, "prazo") == 0) {
        if (v < 0) {
            printf("Erro: prazo nao pode ser negativo.\n");
            return;
        }
        t->prazo = v;
        if (t->estado == TASK_EXECUTANDO || t->estado == TASK_PRONTO)
            t->deadline_abs = (v > 0) ? t->ativacao_abs + v : -1;
        alterou = 1;

    } else if (strcmp(campo, "estado") == 0) {
        if (v < 0 || v > 4) {
            printf("Erro: estado invalido (0=inativo,1=pronto,2=exec,"
                   "3=bloq,4=fim).\n");
            return;
        }
        if (eh_servidor(t)) {
            printf("Erro: o estado de um servidor e gerenciado "
                   "automaticamente pela simulacao.\n");
            return;
        }

        /* valida tudo antes de alterar a simulacao */
        int cur_cpu = -1;
        for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++)
            if (sim->cpu_tarefa[c] == idx) { cur_cpu = c; break; }

        int livre = -1;
        if (v == TASK_EXECUTANDO) {
            if (eh_carga_aperiodica(t)) {
                printf("Erro: tarefas aperiodicas/esporadicas executam apenas "
                       "atraves de um servidor; use o estado PRONTO para "
                       "enfileira-la.\n");
                return;
            }
            livre = cur_cpu;
            /* prefere uma CPU livre ja ligada; senao, uma desligada */
            for (int c = 0; livre == -1 && c < sim->cfg->geral.qtde_cpus; c++)
                if (sim->cpu_tarefa[c] == -1 && sim->cpu_ligada[c]) livre = c;
            for (int c = 0; livre == -1 && c < sim->cfg->geral.qtde_cpus; c++)
                if (sim->cpu_tarefa[c] == -1) livre = c;
            if (livre == -1) {
                printf("Erro: nao ha CPU livre para colocar a tarefa em "
                       "execucao.\n");
                return;
            }
        }

        /* libera a CPU, se ocupada, e a reserva de servidor, se houver */
        for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++) {
            if (sim->cpu_tarefa[c] == idx) sim->cpu_tarefa[c] = -1;
        }
        if (t->servidor_dono >= 0) {
            TaskControlBlock* s = &sim->tarefas[t->servidor_dono];
            if (s->atendendo == idx) s->atendendo = -1;
            /* o servidor nao pode continuar "executando" sem a carga */
            if (s->estado == TASK_EXECUTANDO) {
                s->estado = TASK_PRONTO;
                s->cpu = -1;
            }
            t->servidor_dono = -1;
        }
        fila_remover(sim, idx);

        /* sai de uma espera por mutex/E/S/mensagem (o pedido e abandonado) */
        if (t->estado == TASK_BLOQUEADO && v != TASK_BLOQUEADO) {
            if (t->bloq_motivo == BLOQ_MUTEX || t->bloq_motivo == BLOQ_RECEBE)
                printf("Aviso: '%s' deixou de aguardar (%s); a acao sera "
                       "tentada novamente quando a tarefa executar.\n",
                       t->nome, motivo_str(t));
            t->bloq_motivo = BLOQ_NENHUM;
            t->bloq_recurso = -1;
        }
        /* encerrar a ativacao libera os mutexes que a tarefa possuia */
        if (v == TASK_INATIVO || v == TASK_FINALIZADO) {
            for (int m = 0; m < MAX_RECURSOS; m++)
                if (sim->mutex_dono[m] == idx) liberar_mutex(sim, m, idx, sim->tick);
        }

        if (v == TASK_EXECUTANDO) {
            if (t->restante <= 0) {
                t->restante = t->duracao;
                t->corrido = 0;
                t->ativacao_abs = sim->tick;
                t->deadline_abs = (t->prazo > 0) ? sim->tick + t->prazo : -1;
                t->perdeu_prazo = 0;
                t->prox_acao = 0;
            }
            t->estado = TASK_EXECUTANDO;
            t->cpu = livre;
            t->quantum_cont = 0;
            sim->cpu_tarefa[livre] = idx;
            /*
             * A CPU escolhida pode estar desligada (sem tarefas ate agora):
             * religa-a, senao escalonar/executar a ignorariam e a tarefa
             * ficaria congelada em EXECUTANDO para sempre.
             */
            if (!sim->cpu_ligada[livre]) {
                sim->cpu_ligada[livre] = 1;
                sim->cpu_desligada_desde[livre] = -1;
                printf("CPU %d religada para executar '%s'.\n", livre, t->nome);
            }
        } else {
            if (v == TASK_PRONTO && t->restante <= 0) {
                /* prepara uma nova execucao para a ativacao manual */
                t->restante = t->duracao;
                t->corrido = 0;
                t->ativacao_abs = sim->tick;
                t->deadline_abs = (t->prazo > 0) ? sim->tick + t->prazo : -1;
                t->perdeu_prazo = 0;
                t->quantum_cont = 0;
                t->prox_acao = 0;
            }
            if (v == TASK_BLOQUEADO) {
                t->bloq_motivo = BLOQ_MANUAL;
                t->bloq_recurso = -1;
                t->bloq_desde = sim->tick;
            }
            t->estado = (EstadoTarefa)v;
            t->cpu = -1;
            if (v == TASK_PRONTO && eh_carga_aperiodica(t)) {
                t->tempo_fila = sim->tick;
                fila_enfileirar(sim, idx);
            }
            if (v == TASK_INATIVO && eh_carga_aperiodica(t) && t->ativacoes > 0) {
                printf("Aviso: tarefa aperi./espor. inativada manualmente; ela "
                       "nao sera reativada automaticamente.\n");
            }
        }
        alterou = 1;

    } else if (strcmp(campo, "cor") == 0) {
        if (!ehHex((char*)valor)) {
            printf("Cor da tarefa '%s' invalida.\n", t->nome);
            return;
        }
        strcpy(t->cor, valor);
        alterou = 1;

    } else if (strcmp(campo, "capacidade") == 0) {
        if (!eh_servidor(t)) {
            printf("Erro: apenas servidores possuem capacidade.\n");
            return;
        }
        if (v < 0 || v > t->capacidade_max) {
            printf("Erro: capacidade deve estar entre 0 e %d.\n", t->capacidade_max);
            return;
        }
        t->capacidade = v;
        alterou = 1;

    } else if (strcmp(campo, "id") == 0) {
        printf("Nao eh permitido alterar o id da tarefa.\n");
    } else {
        printf("Campo '%s' nao reconhecido.\n", campo);
    }

    if (alterou) {
        reconstruir_fila(sim);
        sim->acabou = 0; // o usuario pode querer continuar a simulacao
        printf("Modificacao aplicada a '%s'.\n", t->nome);

        ResultadoEscalonabilidade res;
        escalonabilidade_avaliar(sim->tarefas, sim->qtde_tarefas,
                                 &sim->cfg->geral, 0, &res);
        if (!res.viavel)
            printf("Aviso: o sistema NAO esta escalonavel com a configuracao "
                   "atual:\n%s", res.relatorio);
    }
}

/*
 * Comando 'config': mostra ou altera os parametros gerais (algoritmo,
 * quantum e quantidade de CPUs) antes ou durante a simulacao. A alteracao
 * vale a partir do tick atual e e desfeita normalmente pelo 'prev'.
 */
static void debug_config(Simulador* sim, const char* campo, const char* valor) {
    ParametrosGerais* g = &sim->cfg->geral;

    if (!campo) {
        printf("Parametros gerais (valor atual | padrao sugerido):\n");
        printf("  algoritmo = %-5s | %s   (RM, EDF ou FCFS)\n", g->algoritmo,
               PADRAO_ALGORITMO);
        printf("  quantum   = %-5d | %d\n", g->quantum, PADRAO_QUANTUM);
        printf("  cpus      = %-5d | %d\n", g->qtde_cpus, PADRAO_QTDE_CPUS);
        printf("  gantt     = %s\n", sim->arquivo_gantt);
        printf("Use: config <algoritmo|quantum|cpus> <valor>\n");
        return;
    }
    if (!valor) {
        printf("Use: config <algoritmo|quantum|cpus> <valor>\n");
        return;
    }

    if (strcmp(campo, "algoritmo") == 0) {
        char alg[8];
        if (!parser_algoritmo_valido(valor, alg)) {
            printf("Erro: algoritmo '%s' desconhecido. Use RM, EDF ou FCFS.\n", valor);
            return;
        }
        strcpy(g->algoritmo, alg);
        configurar_operacoes(sim);
        printf("Algoritmo alterado para %s a partir do tick %d.\n", alg, sim->tick);

    } else if (strcmp(campo, "quantum") == 0) {
        if (!eh_inteiro_str(valor) || atoi(valor) <= 0) {
            printf("Erro: o quantum deve ser um inteiro maior que zero.\n");
            return;
        }
        g->quantum = atoi(valor);
        printf("Quantum alterado para %d (tarefas que ja consumiram esse tempo "
               "na fatia atual serao preemptadas ao fim do proximo tick).\n",
               g->quantum);

    } else if (strcmp(campo, "cpus") == 0) {
        if (!eh_inteiro_str(valor) || atoi(valor) < 1) {
            printf("Erro: a quantidade de CPUs deve ser um inteiro >= 1.\n");
            return;
        }
        int novo = atoi(valor);
        /* CPUs removidas devolvem suas entidades para a fila de prontos */
        for (int c = novo; c < g->qtde_cpus; c++) {
            int cur = sim->cpu_tarefa[c];
            if (cur < 0) continue;
            TaskControlBlock* ct = &sim->tarefas[cur];
            if (ct->servidor_dono >= 0) {
                sim->tarefas[ct->servidor_dono].estado = TASK_PRONTO;
                sim->tarefas[ct->servidor_dono].cpu = -1;
            }
            ct->estado = TASK_PRONTO;
            ct->cpu = -1;
            ct->quantum_cont = 0;
            ct->tempo_fila = sim->tick;
            sim->cpu_tarefa[c] = -1;
            printf("'%s' saiu da CPU %d (removida) e voltou para a fila de "
                   "prontos.\n", ct->nome, c);
        }
        realocar_cpus(sim, novo);
        printf("Quantidade de CPUs alterada para %d.\n", novo);

    } else {
        printf("Erro: parametro '%s' desconhecido (use algoritmo, quantum ou cpus).\n",
               campo);
        return;
    }

    reconstruir_fila(sim);
    ResultadoEscalonabilidade res;
    escalonabilidade_avaliar(sim->tarefas, sim->qtde_tarefas, g, 0, &res);
    if (!res.viavel)
        printf("Aviso: o sistema NAO esta escalonavel com a configuracao "
               "atual:\n%s", res.relatorio);
}

/*
 * Comando 'adicionar': cria uma tarefa durante a simulacao a partir de uma
 * linha no formato do arquivo. O teste de escalonabilidade e executado ANTES
 * de a tarefa ser aceita (requisito 3 do projeto B): ela so entra se passar
 * no teste sem fazer nenhuma tarefa ja aceita deixar de passar.
 */
static void debug_adicionar(Simulador* sim, char* linha) {
    if (!linha || !*linha) {
        printf("Use: adicionar id;cor;ingresso;duracao;periodo;prazo;lista_eventos\n"
               "     (campos vazios recebem valores padrao)\n");
        return;
    }

    TaskControlBlock nova;
    char msg[256];
    if (!parser_ler_tarefa(linha, &nova, sim->qtde_tarefas, msg, 0)) {
        free(nova.ocorrencias);
        free(nova.acoes);
        printf("Erro: %s\n", strncmp(msg, "linha 0: ", 9) == 0 ? msg + 9 : msg);
        return;
    }

    int dup = 0;
    for (int i = 0; i < sim->qtde_tarefas && !dup; i++)
        dup = nomes_iguais_ci(sim->tarefas[i].nome, nova.nome);
    for (int i = 0; i < sim->cfg->qtde_tarefas && !dup; i++)
        dup = nomes_iguais_ci(sim->cfg->tarefas[i].nome, nova.nome);
    if (dup) {
        printf("Erro: ja existe uma tarefa com o id '%s'.\n", nova.nome);
        free(nova.ocorrencias);
        free(nova.acoes);
        return;
    }

    if (nova.ingresso < sim->tick) {
        printf("Aviso: ingresso %d ja passou; a tarefa sera criada no tick "
               "atual (%d).\n", nova.ingresso, sim->tick);
        nova.ingresso = sim->tick;
    }

    int n = sim->qtde_tarefas;
    TaskControlBlock* tmp = (TaskControlBlock*)malloc((n + 1) * sizeof(TaskControlBlock));
    ResultadoEscalonabilidade* res =
        (ResultadoEscalonabilidade*)malloc(sizeof(ResultadoEscalonabilidade));
    if (!tmp || !res) falha_memoria();

    /* copias rasas: o teste so le os TCBs */
    memcpy(tmp, sim->tarefas, n * sizeof(TaskControlBlock));
    int rej_antes = escalonabilidade_avaliar(tmp, n, &sim->cfg->geral, 1, res);

    memcpy(tmp, sim->tarefas, n * sizeof(TaskControlBlock));
    tmp[n] = nova;
    escalonabilidade_avaliar(tmp, n + 1, &sim->cfg->geral, 1, res);
    int rej_antigas = 0;
    for (int i = 0; i < n; i++) rej_antigas += tmp[i].rejeitada;
    int aceita = !tmp[n].rejeitada && rej_antigas <= rej_antes;

    if (!aceita) {
        printf("Tarefa '%s' REJEITADA pelo teste de escalonabilidade: %s\n%s",
               nova.nome,
               tmp[n].rejeitada ? tmp[n].motivo_rejeicao
                                : "sua inclusao faria tarefas ja aceitas "
                                  "falharem no teste",
               res->relatorio);
        free(nova.ocorrencias);
        free(nova.acoes);
        free(tmp);
        free(res);
        return;
    }
    free(tmp);
    free(res);

    if (sim->qtde_tarefas >= sim->cap_tarefas) {
        int ncap = sim->cap_tarefas * 2;
        TaskControlBlock* novo = (TaskControlBlock*)realloc(sim->tarefas,
            ncap * sizeof(TaskControlBlock));
        if (!novo) falha_memoria();
        sim->tarefas = novo;
        sim->cap_tarefas = ncap;
    }
    /* novo indice no fim: os indices ja usados por eventos nao mudam */
    inicializar_tarefa(&sim->tarefas[sim->qtde_tarefas], &nova);
    sim->qtde_tarefas++;
    free(nova.ocorrencias);
    free(nova.acoes);
    sim->acabou = 0;
    printf("Tarefa '%s' (%s) aceita e incluida; ingresso em t=%d.\n", nova.nome,
           escalonabilidade_nome_tipo(&nova), nova.ingresso);
}

/* Atualiza o SVG e mostra o Gantt textual na tela (requisito 2.3). */
static void debug_mostrar_gantt(const Simulador* sim) {
    gantt_imprimir_console(sim, stdout, 60);
    if (gantt_exportar_svg(sim, sim->arquivo_gantt) == 0)
        printf("Gantt completo atualizado em '%s' (tick %d).\n",
               sim->arquivo_gantt, sim->tick);
    else
        printf("Erro ao gerar o arquivo '%s'.\n", sim->arquivo_gantt);
}

void simulador_executar_debug(Simulador* sim) {
    char cmd[4096];

    /* somente o modo passo-a-passo precisa do historico de undo */
    sim->guardar_undo = 1;

    printf("=== Modo passo-a-passo (debugger) ===\n");
    printf("Comandos: (n)ext, (p)rev, (i)nfo <id>, (s)tatus, "
           "(m)odificar id campo valor,\n");
    printf("          (c)onfig [param valor], (a)dicionar <linha>, (t)este, "
           "(g)antt, (h)elp, (q)uit\n");

    for (;;) {
        printf("\n[tick %d] > ", sim->tick);
        if (!fgets(cmd, sizeof(cmd), stdin)) break;
        cmd[strcspn(cmd, "\r\n")] = '\0';

        char* p = strtok(cmd, " ");
        if (!p) continue;

        if(strcmp(p, "n") == 0 || strcmp(p, "next") == 0) {
            if (sim->acabou) {
                printf("Simulacao ja terminou.\n");
                continue;
            }
            avancar_tick(sim);
            debug_mostrar_gantt(sim);

        } else if (strcmp(p, "p") == 0 || strcmp(p, "prev") == 0) {
            if (sim->qtde_undo > 0) {
                sim->qtde_undo--;
                SnapshotSistema* s = sim->undo[sim->qtde_undo];
                restaurar_snapshot(sim, s);
                liberar_snapshot(s);
                sim->undo[sim->qtde_undo] = NULL;
                debug_mostrar_gantt(sim);
            } else {
                printf("Ja esta no inicio da simulacao.\n");
            }
        } else if (strcmp(p, "s") == 0 || strcmp(p, "status") == 0) {
            debug_status(sim);

        } else if (strcmp(p, "i") == 0 || strcmp(p, "info") == 0) {
            char* arg = strtok(NULL, " ");
            if (!arg) { printf("Use: info <id>\n"); continue; }
            int idx = buscar_tarefa(sim, arg);
            if (idx < 0) avisar_nao_encontrada(sim, arg);
            else debug_info(sim, idx);

        } else if (strcmp(p, "m") == 0 || strcmp(p, "modificar") == 0) {
            char* sid = strtok(NULL, " ");
            char* campo = strtok(NULL, " ");
            char* valor = strtok(NULL, " ");
            if (!sid || !campo || !valor) {
                printf("Use: modificar <id> <campo> <valor>\n");
                continue;
            }
            debug_modificar(sim, sid, campo, valor);
            debug_mostrar_gantt(sim);

        } else if (strcmp(p, "c") == 0 || strcmp(p, "config") == 0) {
            char* campo = strtok(NULL, " ");
            char* valor = strtok(NULL, " ");
            debug_config(sim, campo, valor);
            if (campo && valor) debug_mostrar_gantt(sim);

        } else if (strcmp(p, "a") == 0 || strcmp(p, "adicionar") == 0) {
            char* resto = strtok(NULL, "");
            debug_adicionar(sim, resto);
            if (resto) debug_mostrar_gantt(sim);

        } else if (strcmp(p, "t") == 0 || strcmp(p, "teste") == 0) {
            debug_teste(sim);

        } else if (strcmp(p, "g") == 0 || strcmp(p, "gantt") == 0) {
            debug_mostrar_gantt(sim);

        } else if (strcmp(p, "h") == 0 || strcmp(p, "help") == 0) {
            printf("n/next: avancar 1 tick | p/prev: retroceder 1 tick\n");
            printf("status: estado de todas | info <id>: detalhes de uma tarefa\n");
            printf("modificar <id> <campo> <valor>: campos duracao, periodo, prazo,\n");
            printf("  estado (0=inativo,1=pronto,2=exec,3=bloq,4=fim), cor,\n");
            printf("  capacidade (servidores), eventos (ex.: L1@1,U1@3,IO@2:4,S0@1,R0@0;\n");
            printf("  '-' remove a lista)\n");
            printf("config: mostra parametros | config <algoritmo|quantum|cpus> <valor>\n");
            printf("adicionar id;cor;ingresso;duracao;periodo;prazo;eventos: nova tarefa\n");
            printf("  (passa pelo teste de escalonabilidade antes de ser aceita)\n");
            printf("teste: executa o teste de escalabilidade do estado atual\n");
            printf("gantt: mostrar/desenhar | q: sair\n");

        } else if (strcmp(p, "q") == 0 || strcmp(p, "quit") == 0) {
            gantt_exportar_svg(sim, sim->arquivo_gantt);
            printf("Gantt exportado para '%s'. Saindo.\n", sim->arquivo_gantt);
            break;
        } else {
            printf("Comando desconhecido '%s'. Digite 'h' para ajuda.\n", p);
        }
    }
}

void simulador_liberar(Simulador* sim) {
    if (sim->tarefas) {
        for (int i = 0; i < sim->qtde_tarefas; i++) {
            free(sim->tarefas[i].ocorrencias);
            free(sim->tarefas[i].acoes);
        }
    }
    free(sim->tarefas);
    free(sim->cpu_tarefa);
    free(sim->cpu_ligada);
    free(sim->cpu_desligada_desde);
    fila_limpar(sim);
    for (int i = 0; i < sim->cap_historico; i++)
        liberar_snapshot(sim->historico ? sim->historico[i] : NULL);
    free(sim->historico);
    for (int i = 0; i < sim->cap_undo; i++)
        liberar_snapshot(sim->undo ? sim->undo[i] : NULL);
    free(sim->undo);
    for (int i = 0; i < sim->qtde_retidos; i++) free(sim->retidos[i]);
    free(sim->retidos);
    free(sim->eventos);
}
