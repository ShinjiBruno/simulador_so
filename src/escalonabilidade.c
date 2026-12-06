#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <limits.h>
#include <math.h>
#include "../include/escalonabilidade.h"

static double limite_rm(int n_tarefas) {
    if (n_tarefas <= 0) return 1.0;
    return (double)n_tarefas * (pow(2.0, 1.0 / (double)n_tarefas) - 1.0);
}

/* Acrescenta texto ao relatorio com seguranca contra overflow. */
static void anexar(char* rel, size_t tam, const char* fmt, ...) {
    size_t usado = strlen(rel);
    if (usado >= tam - 1) return;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(rel + usado, tam - usado, fmt, ap);
    va_end(ap);
}

static double chave_prioridade(const TaskControlBlock* t,
                               const ParametrosGerais* geral) {
    if (strcmp(geral->algoritmo, "EDF") == 0) {
        if (t->prazo > 0) return (double)t->prazo;
        if (t->periodo > 0) return (double)t->periodo;
        return 1e18;
    }
    if (strcmp(geral->algoritmo, "FCFS") == 0)
        return (double)t->ingresso;
    if (t->periodo > 0) return (double)t->periodo;
    return 1e18;
}

static int compara_candidatos(const void* pa, const void* pb,
                              const ParametrosGerais* geral,
                              const TaskControlBlock* tarefas) {
    int a = *(const int*)pa;
    int b = *(const int*)pb;
    double ka = chave_prioridade(&tarefas[a], geral);
    double kb = chave_prioridade(&tarefas[b], geral);
    if (ka < kb) return -1;
    if (ka > kb) return 1;
    if (tarefas[a].id != tarefas[b].id)
        return (tarefas[a].id < tarefas[b].id) ? -1 : 1;
    return strcmp(tarefas[a].nome, tarefas[b].nome);
}

const char* escalonabilidade_nome_tipo(const TaskControlBlock* t) {
    switch (t->servidor) {
        case SERV_BACKGROUND:  return "servidor BS (background)";
        case SERV_POLLING:     return "servidor PS (polling)";
        case SERV_DEFERRABLE:  return "servidor DS (deferrable)";
        case SERV_ESPORADICO:  return "servidor SS (esporadico)";
        default: break;
    }
    switch (t->tipo) {
        case TIPO_APERIODICA: return "tarefa aperiodica";
        case TIPO_ESPORADICA: return "tarefa esporadica";
        default:              return "tarefa periodica";
    }
}

int escalonabilidade_avaliar(TaskControlBlock* tarefas, int n,
                             const ParametrosGerais* geral,
                             int aplicar_rejeicao,
                             ResultadoEscalonabilidade* res) {
    memset(res, 0, sizeof(*res));
    res->relatorio[0] = '\0';

    int ncpu = geral->qtde_cpus;
    if (ncpu < 1) ncpu = 1;

    /* Estado local de aceitacao. */
    int* rejeitado = (int*)calloc(n, sizeof(int));
    char** motivos = (char**)calloc(n, sizeof(char*));
    int* candidatos = (int*)malloc(n * sizeof(int));
    if (!rejeitado || !motivos || !candidatos) {
        free(rejeitado); free(motivos); free(candidatos);
        snprintf(res->relatorio, sizeof(res->relatorio),
                 "Erro de memoria ao executar o teste de escalabilidade.\n");
        return n;
    }

    if (aplicar_rejeicao) {
        for (int i = 0; i < n; i++) {
            tarefas[i].rejeitada = 0;
            tarefas[i].motivo_rejeicao[0] = '\0';
        }
    }

    /* Contagem por tipo. */
    for (int i = 0; i < n; i++) {
        switch (tarefas[i].servidor) {
            case SERV_NENHUM:
                if (tarefas[i].tipo == TIPO_APERIODICA) res->n_aperiodicas++;
                else if (tarefas[i].tipo == TIPO_ESPORADICA) res->n_esporadicas++;
                else res->n_periodicas++;
                break;
            default:
                res->n_servidores++;
                break;
        }
    }

    int ncand = 0;
    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &tarefas[i];
        if (t->servidor == SERV_BACKGROUND) continue; // nao reserva capacidade
        if (t->tipo != TIPO_PERIODICA) continue;
        if (t->periodo <= 0) continue;
        candidatos[ncand++] = i;
    }

    //insercao (o conjunto e pequeno)
    for (int i = 1; i < ncand; i++) {
        int chave = candidatos[i];
        int j = i - 1;
        while (j >= 0 &&
               compara_candidatos(&candidatos[j], &chave, geral, tarefas) > 0) {
            candidatos[j + 1] = candidatos[j];
            j--;
        }
        candidatos[j + 1] = chave;
    }

    double U = 0.0;
    int aceitas_per = 0;
    int bloqueado = 0; // apos uma falha, as tarefas de menor prioridade tambem falham
    for (int k = 0; k < ncand; k++) {
        int i = candidatos[k];
        TaskControlBlock* t = &tarefas[i];

        if (bloqueado) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "rejeitada porque uma tarefa de maior prioridade ja "
                         "fez a carga periodica exceder o limite do %s",
                         (strcmp(geral->algoritmo, "EDF") == 0) ? "EDF" : "RM");
            continue;
        }

        if (t->duracao > t->periodo) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "duracao (%d) maior que o periodo (%d); a tarefa nunca "
                         "conseguiria cumprir o prazo", t->duracao, t->periodo);
            continue;
        }

        double u_t = (double)t->duracao / (double)t->periodo;
        double U_novo = U + u_t;
        int n_novo = aceitas_per + 1;
        double limite = (strcmp(geral->algoritmo, "EDF") == 0)
                        ? (double)ncpu
                        : limite_rm(n_novo) * (double)ncpu;

        if (U_novo <= limite + 1e-9) {
            U = U_novo;
            aceitas_per = n_novo;
        } else {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "utilizacao acumulada %.3f excede o limite %s %.3f "
                         "para %d tarefa(s) em %d CPU(s)", U_novo,
                         (strcmp(geral->algoritmo, "EDF") == 0) ? "EDF" : "RM",
                         limite, n_novo, ncpu);
            bloqueado = 1;
        }
    }

    res->utilizacao = U;
    res->limite = (strcmp(geral->algoritmo, "EDF") == 0)
                  ? (double)ncpu
                  : limite_rm(aceitas_per) * (double)ncpu;

    double cap_servidores = 0.0;
    int tem_bs = 0;
    for (int i = 0; i < n; i++) {
        TaskControlBlock* s = &tarefas[i];
        if (s->servidor == SERV_NENHUM || rejeitado[i]) continue;
        if (s->servidor == SERV_BACKGROUND) tem_bs = 1;
        else if (s->periodo > 0) cap_servidores += (double)s->duracao / s->periodo;
    }
    int tem_servidor = tem_bs || (cap_servidores > 0.0);

    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &tarefas[i];
        if (t->servidor != SERV_NENHUM) continue;
        if (t->tipo != TIPO_ESPORADICA) continue;

        if (t->min_intervalo <= 0) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "intervalo minimo invalido (%d)", t->min_intervalo);
            continue;
        }
        if (!tem_servidor) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "nenhum servidor aceito para atender a tarefa esporadica");
            continue;
        }
        if (t->duracao > t->min_intervalo) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "duracao (%d) maior que o intervalo minimo entre "
                         "ativacoes (%d)", t->duracao, t->min_intervalo);
            continue;
        }

        double demanda = (double)t->duracao / (double)t->min_intervalo;
        if (!tem_bs && demanda > cap_servidores + 1e-9) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "demanda %.3f (C/min) excede a capacidade reservada "
                         "pelos servidores (%.3f)", demanda, cap_servidores);
            continue;
        }
    }

    double demanda_esp_total = 0.0;
    int primeira_esp = INT_MAX;
    int ultima_esp = INT_MIN;
    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &tarefas[i];
        if (t->servidor != SERV_NENHUM) continue;
        if (t->tipo != TIPO_ESPORADICA) continue;
        if (rejeitado[i] || t->qtde_ocorrencias <= 0) continue;

        int ini = t->ingresso + t->ocorrencias[0];
        int fim = t->ingresso + t->ocorrencias[t->qtde_ocorrencias - 1] +
                  ((t->prazo > 0) ? t->prazo : t->min_intervalo);
        if (ini < primeira_esp) primeira_esp = ini;
        if (fim > ultima_esp) ultima_esp = fim;
        demanda_esp_total += (double)t->qtde_ocorrencias * (double)t->duracao;
    }

    double taxa_esp = 0.0;
    if (demanda_esp_total > 0.0) {
        double horizonte = (ultima_esp > primeira_esp)
                           ? (double)(ultima_esp - primeira_esp) : 1.0;
        taxa_esp = demanda_esp_total / horizonte;
    }

    if (!tem_bs && taxa_esp > cap_servidores + 1e-9) {
        for (int i = 0; i < n; i++) {
            TaskControlBlock* t = &tarefas[i];
            if (t->servidor != SERV_NENHUM) continue;
            if (t->tipo != TIPO_ESPORADICA) continue;
            if (rejeitado[i]) continue;

            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "demanda total das ocorrencias (%.3f) excede a "
                         "capacidade reservada pelos servidores (%.3f)",
                         taxa_esp, cap_servidores);
        }
    }

    for (int i = 0; i < n; i++) {
        TaskControlBlock* t = &tarefas[i];
        if (t->servidor != SERV_NENHUM) continue;
        if (t->tipo != TIPO_APERIODICA) continue;
        if (!tem_servidor) {
            rejeitado[i] = 1;
            motivos[i] = (char*)malloc(TAM_MOTIVO);
            if (motivos[i])
                snprintf(motivos[i], TAM_MOTIVO,
                         "nenhum servidor aceito para atender a tarefa aperiodica");
        }
    }

    int total_rej = 0;
    for (int i = 0; i < n; i++) if (rejeitado[i]) total_rej++;
    res->rejeitadas = total_rej;
    res->aceitas = n - total_rej;
    res->viavel = (total_rej == 0);

    char* rel = res->relatorio;
    size_t tam = sizeof(res->relatorio);

    anexar(rel, tam,
           "Teste de escalabilidade (%s, %d CPU(s)):\n",
           geral->algoritmo, ncpu);
    anexar(rel, tam,
           "  carga periodica (tarefas + servidores, exceto BS): U = %.3f; "
           "limite %s = %.3f\n",
           res->utilizacao,
           (strcmp(geral->algoritmo, "EDF") == 0) ? "EDF" : "RM",
           res->limite);
    anexar(rel, tam,
           "  tarefas: %d periodica(s), %d aperiodica(s), %d esporadica(s), "
           "%d servidor(es)\n",
           res->n_periodicas, res->n_aperiodicas, res->n_esporadicas,
           res->n_servidores);
    if (res->n_esporadicas > 0) {
        anexar(rel, tam,
               "  demanda esporadica informada: %.3f; capacidade dos "
               "servidores: %.3f%s\n",
               taxa_esp, cap_servidores,
               tem_bs ? " (BS presente: melhor esforco)" : "");
    }

    if (total_rej == 0) {
        anexar(rel, tam, "  resultado: sistema ESCALONAVEL - todas as tarefas aceitas.\n");
    } else {
        anexar(rel, tam,
               "  resultado: %d tarefa(s) rejeitada(s) e %d aceita(s).\n",
               total_rej, res->aceitas);
        for (int i = 0; i < n; i++) {
            if (!rejeitado[i]) continue;
            anexar(rel, tam, "    - '%s' (%s): %s\n",
                   tarefas[i].nome, escalonabilidade_nome_tipo(&tarefas[i]),
                   motivos[i] ? motivos[i] : "nao aceita");
        }
    }

    if (aplicar_rejeicao) {
        for (int i = 0; i < n; i++) {
            tarefas[i].rejeitada = rejeitado[i];
            if (rejeitado[i]) {
                snprintf(tarefas[i].motivo_rejeicao, TAM_MOTIVO, "%s",
                         motivos[i] ? motivos[i] : "nao aceita");
            } else {
                tarefas[i].motivo_rejeicao[0] = '\0';
            }
        }
    }

    for (int i = 0; i < n; i++) free(motivos[i]);
    free(motivos);
    free(rejeitado);
    free(candidatos);
    return total_rej;
}
