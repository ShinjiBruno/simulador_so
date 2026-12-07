#ifndef EVENTO_H
#define EVENTO_H

#include <stddef.h>
#include "task.h"

//tipos de evento visualizaveis no gantt
typedef enum {
    EVT_CHEGADA        = 0, // nova tarefa criada no sistema
    EVT_FIM            = 1, // tarefa terminou sua execucao
    EVT_DEADLINE       = 2, // tarefa perdeu o prazo
    EVT_SORTEIO        = 3, // desempate resolvido por sorteio
    EVT_DESLIGA        = 4, // cpu desligada por ociosidade
    EVT_QUANTUM        = 5, // preempcao por esgotamento do quantum
    EVT_REABASTECIMENTO = 6, // servidor esporadico recuperou capacidade
    EVT_MUTEX_LOCK     = 7, // tarefa obteve o mutex (recurso = id do mutex)
    EVT_MUTEX_UNLOCK   = 8, // tarefa liberou o mutex
    EVT_IO             = 9, // inicio de uma operacao de E/S
    EVT_ENVIO          = 10, // envio de mensagem (recurso = canal)
    EVT_RECEBIMENTO    = 11, // recebimento de mensagem (recurso = canal)
    EVT_BLOQUEIO       = 12, // tarefa suspensa (mutex ocupado, E/S, canal vazio)
    EVT_DESBLOQUEIO    = 13  // tarefa suspensa voltou a ficar pronta
} TipoEvento;

//um ponto de evento registrado na timeline do gantt
typedef struct {
    int         tick;     // instante em que o evento ocorre
    int         id_tarefa;// tarefa relacionada (-1 se nenhuma)
    int         cpu;      // CPU relacionada (-1 se nenhuma)
    TipoEvento  tipo;     // tipo do evento
    int         recurso;  // mutex/canal relacionado (-1 se nenhum)
} EventoGantt;

/*
 * Converte o campo `lista_eventos` de uma tarefa periodica/aperiodica em um
 * vetor de acoes ordenado por instante. Sintaxe (sem diferenciar caixa),
 * itens separados por virgula:
 *
 *   Lm@t    solicita o mutex m apos t ticks de execucao
 *   Um@t    libera o mutex m
 *   IO@t:d  E/S de d ticks (a tarefa fica suspensa)
 *   Sc@t    envia mensagem pelo canal c
 *   Rc@t    recebe mensagem do canal c (suspende enquanto o canal estiver vazio)
 *
 * Retorna 1 em caso de sucesso (lista vazia gera *qtde = 0) ou 0 com a
 * mensagem de erro em `msg_erro` (256 bytes).
 */
int evento_parse_acoes(const char* s, int duracao, AcaoTarefa** saida,
                       int* qtde, char* msg_erro, int nr_linha);

// Escreve a acao no mesmo formato aceito pelo parser (ex.: "L1@2").
void evento_formatar_acao(const AcaoTarefa* a, char* buf, size_t tam);

#endif
