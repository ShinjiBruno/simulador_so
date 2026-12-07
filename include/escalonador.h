#ifndef ESCALONADOR_H
#define ESCALONADOR_H

#include "task.h"

typedef struct OperacoesEscalonador {
    const char* nome;
    
    //int (*escalona)(struct OperacoesEscalonador* self, TaskControlBlock* tarefas, int n, int tick, const int* cpu_tarefa, int qtde_cpus, int* sorteio);
    
    //'a eh mais prioritaria que 'b'?
    int (*algoritmo_compara_prioridade)(const TaskControlBlock* a, const TaskControlBlock* b);
} OperacoesEscalonador;

typedef enum {
    ERROR,
    ALG_RM, 
    ALG_EDF, 
    ALG_FCFS
} Algortimo_Escalonamento;

/*
 * Retorna o indice da entidade PRONTA (tarefa periodica ou servidor) mais
 * prioritaria, ou -1. `*sorteio` = 1 se a escolha precisou de sorteio.
 */
int escalona(OperacoesEscalonador operacao, TaskControlBlock* tarefas, int n, int tick,
             int* sorteio);

/*
 * Ordem completa (algoritmo + criterios de desempate 1 a 4 do requisito
 * 4.3): 1 = 'a' antes de 'b'; 0 = 'b' antes de 'a'; -1 = empate total
 * (so resolvido por sorteio).
 */
int escalonador_compara(OperacoesEscalonador operacao, const TaskControlBlock* a,
                        const TaskControlBlock* b, int tick);

int compara_prioridadeRM(const TaskControlBlock* a, const TaskControlBlock* b);

int compara_prioridadeEDF(const TaskControlBlock* a, const TaskControlBlock* b);

int compara_prioridadeFCFS(const TaskControlBlock* a, const TaskControlBlock* b);

#endif