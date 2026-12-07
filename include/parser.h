#ifndef PARSER_H
#define PARSER_H

#include "task.h"

#define MAX_PARAMETROS_GERAIS 3
#define MAX_PARAMETROS_TAREFA 7

/*
 * Valores padrao sugeridos para os parametros (requisito 3.2 do projeto A).
 * Sao usados quando o campo e omitido/vazio no arquivo e podem ser
 * sobrescritos pelo arquivo, pela linha de comando ou pelo debugger.
 */
#define PADRAO_ALGORITMO "RM"
#define PADRAO_QUANTUM   2
#define PADRAO_QTDE_CPUS 1
#define PADRAO_INGRESSO  0
#define PADRAO_DURACAO   1
#define PADRAO_PERIODO   10  // prazo padrao = periodo (deadline implicito)

// Parametros gerais 
typedef struct {
    char algoritmo[8];  
    int  quantum;
    int  qtde_cpus;
} ParametrosGerais;

typedef struct {
    ParametrosGerais geral;
    TaskControlBlock *tarefas;   // vetor dinamico (sem limite de tarefas)
    int              qtde_tarefas;
} Configuracao;

Configuracao* carregarConfiguracao(const char* caminho, char* msg_erro);

/*
 * Le uma linha de tarefa "id;cor;ingresso;duracao;periodo;prazo;lista_eventos"
 * (mesmo formato do arquivo) em `t`. Campos vazios/omitidos recebem os
 * valores padrao (com aviso). `indice` e usado para sugerir a cor/ID padrao.
 * Retorna 1 = ok; 0 = erro (mensagem em msg_erro, 256 bytes). A linha e
 * modificada. Usado pelo carregamento e pela inclusao de tarefas no debug.
 */
int parser_ler_tarefa(char* linha, TaskControlBlock* t, int indice,
                      char* msg_erro, int nr_linha);

/*
 * Normaliza o nome do algoritmo (sem diferenciar caixa) em `saida`.
 * Retorna 1 se for um algoritmo suportado (RM, EDF ou FCFS).
 */
int parser_algoritmo_valido(const char* s, char saida[8]);

//ordena tarefas pelo id
void quicksort_tarefas(TaskControlBlock* tarefas, int inicio, int fim);

// libera toda a memoria alocada por carregarConfiguracao() 
void liberarConfiguracao(Configuracao* cfg);

#endif
