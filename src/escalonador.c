#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <limits.h>
#include "../include/escalonador.h"

/*
 * ---------------------------------------------------------------------------
 * Escalonador
 * ---------------------------------------------------------------------------
 * O escalonador e independente da simulacao (requisito 4.2 do projeto A):
 * cada algoritmo e apenas uma funcao de comparacao de prioridade
 * (OperacoesEscalonador.algoritmo_compara_prioridade) e a funcao `escalona`
 * aplica essa comparacao e os criterios de desempate do requisito 4.3 para
 * devolver a proxima entidade a executar. Incluir um novo algoritmo exige
 * somente uma nova funcao compara_prioridadeXXX.
 *
 * Convencao das funcoes de comparacao: 1 = 'a' mais prioritaria que 'b';
 * 0 = 'b' mais prioritaria; -1 = mesma prioridade (vai para o desempate).
 * ---------------------------------------------------------------------------
 */

/*
 * Criterio (1): a entidade estava executando imediatamente antes do
 * escalonamento? Vale para quem esta em uma CPU agora (decisao de
 * preempcao) e para quem executou no tick anterior e foi liberado sem ceder
 * a CPU voluntariamente (ex.: servidor que concluiu uma carga e ainda tem
 * fila, tarefa reativada no mesmo instante em que terminou). A entidade cujo
 * quantum expirou NAO e favorecida: ela cedeu a CPU por tempo compartilhado e
 * favorece-la anularia o proprio quantum.
 */
static int executava_antes(const TaskControlBlock* t, int tick) {
    if (t->estado == TASK_EXECUTANDO) return 1;
    return t->ultimo_tick_exec == tick - 1 && t->quantum_expirou_cpu < 0;
}

static int eh_background(const TaskControlBlock* t) {
    return t->servidor == SERV_BACKGROUND;
}

/* Prazo relativo para o criterio (2): sem prazo (0) equivale a infinito. */
static int prazo_efetivo(const TaskControlBlock* t) {
    return (t->prazo > 0) ? t->prazo : INT_MAX;
}

/*
 * Criterios de desempate do requisito 4.3, nessa ordem:
 * (1) quem executava imediatamente antes; (2) menor prazo; (3) ingresso
 * mais antigo; (4) menor duracao. Retorna 1/0 como as comparacoes de
 * prioridade e -1 se ainda houver empate (criterio 5: sorteio).
 */
static int desempate_prioridade(const TaskControlBlock* a,
                                const TaskControlBlock* b, int tick) {
    int ea = executava_antes(a, tick);
    int eb = executava_antes(b, tick);
    if (ea != eb) return ea;

    int pa = prazo_efetivo(a), pb = prazo_efetivo(b);
    if (pa != pb) return (pa < pb);

    if (a->ingresso != b->ingresso)
        return (a->ingresso < b->ingresso);

    if (a->duracao != b->duracao)
        return (a->duracao < b->duracao);

    return -1; 
}

int escalonador_compara(OperacoesEscalonador operacao, const TaskControlBlock* a,
                        const TaskControlBlock* b, int tick) {
    int r = operacao.algoritmo_compara_prioridade(a, b);
    if (r != -1) return r;
    return desempate_prioridade(a, b, tick);
}

//retorna o indice da tarefa mais prioritaria entre as prontas. -1 se nao tiver nenhuma
int escalona(OperacoesEscalonador operacao, TaskControlBlock* tarefas, int n, int tick,
             int* sorteio) {
    *sorteio = 0;

    int melhor = -1;
    int empates = 0; // quantas entidades empatam totalmente com `melhor`

    for (int i = 0; i < n; i++) {
        if (tarefas[i].estado != TASK_PRONTO) continue;

        /* carga aperi./espor. so executa atraves de um servidor */
        if (tarefas[i].servidor == SERV_NENHUM &&
            tarefas[i].tipo != TIPO_PERIODICA) continue;

        if (melhor == -1) {
            melhor = i;
            empates = 1;
            continue;
        }

        int r = escalonador_compara(operacao, &tarefas[i], &tarefas[melhor], tick);
        if (r == 1) {
            /* novo melhor estrito: qualquer empate anterior deixa de valer */
            melhor = i;
            empates = 1;
            *sorteio = 0;
        } else if (r == -1) {
            /*
             * Criterio (5): sorteio uniforme entre todas as empatadas
             * (reservoir sampling): a k-esima empatada substitui a escolhida
             * com probabilidade 1/k, dando a mesma chance a todas.
             */
            empates++;
            if (rand() % empates == 0) melhor = i;
            *sorteio = 1;
        }
    }

    return melhor;
}

/* Rate Monotonic: menor periodo = maior prioridade; BS sempre por ultimo. */
int compara_prioridadeRM(const TaskControlBlock* a, const TaskControlBlock* b){
    if (eh_background(a) || eh_background(b)) {
        if (eh_background(a) && eh_background(b)) return -1;
        return !eh_background(a);
    }
    if(a->periodo == b->periodo) return -1;
    return (a->periodo < b->periodo) ;
}

/*
 * EDF: menor deadline absoluto = maior prioridade. Ativacoes sem prazo
 * (deadline_abs = -1) sao tratadas como deadline infinito, ficando atras de
 * qualquer tarefa com prazo.
 */
int compara_prioridadeEDF(const TaskControlBlock* a, const TaskControlBlock* b){
    if (eh_background(a) || eh_background(b)) {
        if (eh_background(a) && eh_background(b)) return -1;
        return !eh_background(a);
    }
    int da = (a->deadline_abs < 0) ? INT_MAX : a->deadline_abs;
    int db = (b->deadline_abs < 0) ? INT_MAX : b->deadline_abs;
    if(da == db) return -1;
    return (da < db);
}

int compara_prioridadeFCFS(const TaskControlBlock* a, const TaskControlBlock* b){
    // O Background Server sempre tem a menor prioridade, inclusive no FCFS.
    if (eh_background(a) || eh_background(b)) {
        if (eh_background(a) && eh_background(b)) return -1;
        return !eh_background(a);
    }
    // FCFS ordena por quem entrou primeiro na fila de prontos. O campo
    // tempo_fila e atualizado a cada (re)colocacao na fila, inclusive na
    // preempcao por quantum, o que transforma o FCFS em Round-Robin quando o
    // quantum expira: a tarefa preemptada vai para o fim da fila.
    if(a->tempo_fila == b->tempo_fila) return -1;
    return (a->tempo_fila < b->tempo_fila);
}
