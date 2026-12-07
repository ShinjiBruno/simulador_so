#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../include/evento.h"

/*
 * ---------------------------------------------------------------------------
 * Leitura da lista de eventos de sincronizacao (mutex, E/S e mensagens)
 * ---------------------------------------------------------------------------
 * O enunciado so define o formato da lista para tarefas esporadicas
 * (instantes de chegada). Para as demais tarefas o campo `lista_eventos` foi
 * usado para descrever as interacoes da tarefa com o sistema operacional. Os
 * instantes sao relativos ao tempo de CPU executado na ativacao, porque e a
 * execucao do codigo da tarefa que provoca a acao (ex.: apos 2 ticks de
 * processamento a tarefa entra na secao critica). Assim, a mesma lista vale
 * para todas as ativacoes de uma tarefa periodica.
 * ---------------------------------------------------------------------------
 */

static char* trim_ev(char* s) {
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    char* fim = s + strlen(s) - 1;
    while (fim > s && isspace((unsigned char)*fim)) *fim-- = '\0';
    return s;
}

/* Le um inteiro nao negativo; avanca *p. Retorna -1 se nao houver digitos. */
static int ler_natural(const char** p) {
    if (!isdigit((unsigned char)**p)) return -1;
    long v = 0;
    while (isdigit((unsigned char)**p)) {
        v = v * 10 + (**p - '0');
        if (v > 1000000000L) return -1; // evita overflow em valores absurdos
        (*p)++;
    }
    return (int)v;
}

/*
 * Interpreta um unico item da lista. Retorna 1 = ok; 0 = erro de sintaxe.
 */
static int parse_item(const char* item, AcaoTarefa* a) {
    const char* p = item;
    char c0 = (char)toupper((unsigned char)p[0]);

    a->recurso = -1;
    a->duracao = 0;

    if (c0 == 'I' && toupper((unsigned char)p[1]) == 'O') {
        a->tipo = ACAO_IO;
        p += 2;
    } else {
        switch (c0) {
            case 'L': a->tipo = ACAO_LOCK;   break;
            case 'U': a->tipo = ACAO_UNLOCK; break;
            case 'S': a->tipo = ACAO_ENVIA;  break;
            case 'R': a->tipo = ACAO_RECEBE; break;
            default: return 0;
        }
        p++;
        a->recurso = ler_natural(&p);
        if (a->recurso < 0) return 0;
    }

    if (*p != '@') return 0;
    p++;
    a->instante = ler_natural(&p);
    if (a->instante < 0) return 0;

    if (a->tipo == ACAO_IO) {
        if (*p != ':') return 0;
        p++;
        a->duracao = ler_natural(&p);
        if (a->duracao < 0) return 0;
    }
    return *p == '\0';
}

int evento_parse_acoes(const char* s, int duracao, AcaoTarefa** saida,
                       int* qtde, char* msg_erro, int nr_linha) {
    *saida = NULL;
    *qtde = 0;
    if (s == NULL || *s == '\0') return 1;

    /* copia dinamica: a lista pode ser arbitrariamente longa */
    char* copia = (char*)malloc(strlen(s) + 1);
    if (!copia) {
        snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
        return 0;
    }
    strcpy(copia, s);

    int cap = 8, n = 0;
    AcaoTarefa* vet = (AcaoTarefa*)malloc(cap * sizeof(AcaoTarefa));
    if (!vet) {
        free(copia);
        snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
        return 0;
    }

    char* p = copia;
    while (p) {
        char* virgula = strchr(p, ',');
        if (virgula) *virgula = '\0';
        char* item = trim_ev(p);
        AcaoTarefa a;

        if (*item == '\0' || !parse_item(item, &a)) {
            snprintf(msg_erro, 256,
                     "linha %d: evento '%s' invalido em lista_eventos. Use "
                     "Lm@t (lock mutex), Um@t (unlock), IO@t:d (E/S), Sc@t "
                     "(envia no canal) ou Rc@t (recebe), separados por virgula.",
                     nr_linha, item);
            goto erro;
        }
        if (a.recurso >= MAX_RECURSOS) {
            snprintf(msg_erro, 256,
                     "linha %d: evento '%s' usa o recurso %d; os ids de mutex/"
                     "canal devem estar entre 0 e %d.", nr_linha, item,
                     a.recurso, MAX_RECURSOS - 1);
            goto erro;
        }
        if (a.tipo == ACAO_IO && a.duracao <= 0) {
            snprintf(msg_erro, 256,
                     "linha %d: evento '%s': a duracao da E/S deve ser > 0.",
                     nr_linha, item);
            goto erro;
        }
        /*
         * Acoes que suspendem a tarefa precisam ocorrer antes do fim da
         * execucao; liberar mutex/enviar mensagem pode ocorrer no ultimo
         * instante (t == duracao).
         */
        int bloqueante = (a.tipo == ACAO_LOCK || a.tipo == ACAO_IO ||
                          a.tipo == ACAO_RECEBE);
        if ((bloqueante && a.instante >= duracao) ||
            (!bloqueante && a.instante > duracao)) {
            snprintf(msg_erro, 256,
                     "linha %d: evento '%s' ocorre no instante %d, fora da "
                     "execucao da tarefa (duracao %d).", nr_linha, item,
                     a.instante, duracao);
            goto erro;
        }

        if (n >= cap) {
            cap *= 2;
            AcaoTarefa* novo = (AcaoTarefa*)realloc(vet, cap * sizeof(AcaoTarefa));
            if (!novo) {
                snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
                goto erro;
            }
            vet = novo;
        }

        /* insercao ordenada e estavel por instante */
        int j = n;
        while (j > 0 && vet[j - 1].instante > a.instante) {
            vet[j] = vet[j - 1];
            j--;
        }
        vet[j] = a;
        n++;

        p = virgula ? virgula + 1 : NULL;
    }

    /* coerencia dos mutexes: nao pode obter duas vezes nem liberar sem obter */
    {
        unsigned char possui[MAX_RECURSOS];
        memset(possui, 0, sizeof(possui));
        for (int k = 0; k < n; k++) {
            char desc[32];
            evento_formatar_acao(&vet[k], desc, sizeof(desc));
            if (vet[k].tipo == ACAO_LOCK) {
                if (possui[vet[k].recurso]) {
                    snprintf(msg_erro, 256,
                             "linha %d: evento '%s' solicita o mutex %d que a "
                             "tarefa ja possui (impasse consigo mesma).",
                             nr_linha, desc, vet[k].recurso);
                    goto erro;
                }
                possui[vet[k].recurso] = 1;
            } else if (vet[k].tipo == ACAO_UNLOCK) {
                if (!possui[vet[k].recurso]) {
                    snprintf(msg_erro, 256,
                             "linha %d: evento '%s' libera o mutex %d que a "
                             "tarefa nao obteve antes.", nr_linha, desc,
                             vet[k].recurso);
                    goto erro;
                }
                possui[vet[k].recurso] = 0;
            }
        }
    }

    free(copia);
    if (n == 0) {
        free(vet);
        return 1;
    }
    *saida = vet;
    *qtde = n;
    return 1;

erro:
    free(copia);
    free(vet);
    return 0;
}

void evento_formatar_acao(const AcaoTarefa* a, char* buf, size_t tam) {
    switch (a->tipo) {
        case ACAO_LOCK:   snprintf(buf, tam, "L%d@%d", a->recurso, a->instante); break;
        case ACAO_UNLOCK: snprintf(buf, tam, "U%d@%d", a->recurso, a->instante); break;
        case ACAO_ENVIA:  snprintf(buf, tam, "S%d@%d", a->recurso, a->instante); break;
        case ACAO_RECEBE: snprintf(buf, tam, "R%d@%d", a->recurso, a->instante); break;
        default:          snprintf(buf, tam, "IO@%d:%d", a->instante, a->duracao); break;
    }
}
