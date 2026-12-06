#ifndef ESCALONABILIDADE_H
#define ESCALONABILIDADE_H

#include "parser.h"


typedef struct {
    int    n_periodicas;
    int    n_servidores;
    int    n_aperiodicas;
    int    n_esporadicas;
    int    aceitas;
    int    rejeitadas;
    double utilizacao;   // carga periodica aceita (C/P)
    double limite;       // limite de escalabilidade correspondente
    int    viavel;       // 1 = todas as tarefas foram aceitas
    char   relatorio[8192];
} ResultadoEscalonabilidade;

int escalonabilidade_avaliar(TaskControlBlock* tarefas, int n,
                             const ParametrosGerais* geral,
                             int aplicar_rejeicao,
                             ResultadoEscalonabilidade* res);

const char* escalonabilidade_nome_tipo(const TaskControlBlock* t);

#endif
