#ifndef SIMULADOR_H
#define SIMULADOR_H
#include "task.h"
#include "parser.h"
#include "evento.h"
#include "escalonador.h"
#include "../lib/queue/queue.h"

#define MAX_EXECUCOES 10
#define MAX_TICKS 100000

typedef enum {
    MODO_COMPLETO = 0,
    MODO_DEBUG    = 1
} ModoExecucao;

typedef struct {
    TaskControlBlock tcb;
} SnapshotTarefa;

/*
 * Snapshot do estado global. O mesmo formato e usado em dois historicos com
 * finalidades diferentes:
 *   - historico visual: estado ESCALONADO da fatia [t, t+1) (salvo logo antes
 *     de executar o tick); e o que o Gantt desenha;
 *   - historico de undo: estado no INICIO de avancar_tick, antes de qualquer
 *     fase do tick; restaura-lo devolve exatamente o estado "[tick t] >".
 */
typedef struct {
    int             tick;
    int             qtde_tarefas;
    int             qtde_eventos; // eventos registrados ate o snapshot
    int             qtde_historico; // (undo) tamanho do historico visual
    int             acabou;         // (undo)
    ParametrosGerais geral;         // algoritmo/quantum/CPUs no instante
    int             mutex_dono[MAX_RECURSOS]; // (undo) dono de cada mutex
    int             canal_msgs[MAX_RECURSOS]; // (undo) mensagens por canal
    QueueNode*      prontos;
    SnapshotTarefa *snapshots;   // vetor com qtde_tarefas entradas
    int            *cpu_tarefa;  // tarefa em cada CPU no instante
    int            *cpu_ligada;  // 1 se a CPU esta ligada
    int            *cpu_desligada_desde; // (undo) controle de EVT_DESLIGA
} SnapshotSistema;

// estado completo do simulador
typedef struct {
    Configuracao   *cfg;

    // tarefas em execucao de simulacao (somente as aceitas pelo teste de
    // escalonabilidade; tarefas podem ser incluidas durante o debug)
    TaskControlBlock *tarefas;
    int               qtde_tarefas;
    int               cap_tarefas;

    /*
     * Fila global de tarefas aperiodicas/esporadicas prontas para execucao
     * (requisito 2.2 do projeto B). Os elementos guardam o INDICE da tarefa
     * no vetor `tarefas` (codificado como (indice+1) para nunca ser NULL).
     * Tarefas periodicas e servidores NAO usam esta fila: elas participam
     * diretamente do escalonamento.
     */
    QueueNode*      prontos;

    int *cpu_tarefa;  // indice da tarefa em cada CPU (-1 = livre)
    int *cpu_ligada;  // 1 = ligada, 0 = desligada
    int *cpu_desligada_desde; // tick em que foi desligada (-1)

    // relogio global
    int tick;

    int acabou;

    // historico visual (uma fatia [t, t+1) por tick; usado pelo Gantt)
    SnapshotSistema **historico;
    int                qtde_historico;
    int                cap_historico;

    // historico de undo (estado no inicio de cada tick; so no modo debug)
    SnapshotSistema **undo;
    int                qtde_undo;
    int                cap_undo;
    int                guardar_undo;

    // recursos de sincronizacao
    int mutex_dono[MAX_RECURSOS]; // indice da tarefa dona (-1 = livre)
    int canal_msgs[MAX_RECURSOS]; // mensagens pendentes em cada canal

    // vetores substituidos durante o debug (ainda referenciados por snapshots)
    void **retidos;
    int    qtde_retidos;
    int    cap_retidos;

    const char *arquivo_gantt; // caminho do SVG gerado (padrao "gantt.svg")

    EventoGantt *eventos;
    int          qtde_eventos;
    int          cap_eventos;

    int sorteio_ultimo_tick;
    unsigned int semente; // base do gerador aleatorio (sorteios reprodutiveis)

    OperacoesEscalonador operacoes;

} Simulador;

int simulador_iniciar(Simulador* sim, Configuracao* cfg);

// Libera toda a memoria do simulador
void simulador_liberar(Simulador* sim);


//executa em modo completo
void simulador_executar_completo(Simulador* sim);

// roda o loop interativo do modo debug
void simulador_executar_debug(Simulador* sim);

#endif
