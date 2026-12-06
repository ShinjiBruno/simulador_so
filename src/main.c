#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/simulador.h"
#include "../include/parser.h"
#include "../include/escalonabilidade.h"


static void imprimir_uso(const char* prog) {
    printf("Uso: %s [-c | -d] <arquivo de configuracao>\n", prog);
}

/*
 * Mostra como cada linha do arquivo foi classificada: tarefa periodica,
 * aperiodica, esporadica ou servidor (BS/PS/DS/SS). Ajuda o usuario a
 * conferir a configuracao antes da simulacao.
 */
static void imprimir_classificacao(const Configuracao* cfg) {
    printf("\n=== Tarefas carregadas ===\n");
    for (int i = 0; i < cfg->qtde_tarefas; i++) {
        const TaskControlBlock* t = &cfg->tarefas[i];
        if (t->rejeitada) {
            printf("  %-8s %-30s REJEITADA: %s\n", t->nome,
                   escalonabilidade_nome_tipo(t), t->motivo_rejeicao);
            continue;
        }
        if (t->servidor != SERV_NENHUM) {
            printf("  %-8s %-30s C=%d P=%d D=%d (ingresso=%d)\n",
                   t->nome, escalonabilidade_nome_tipo(t),
                   t->duracao, t->periodo, t->prazo, t->ingresso);
        } else if (t->tipo == TIPO_ESPORADICA) {
            printf("  %-8s %-30s C=%d min=%d D=%d ocorrencias=%d (ingresso=%d)\n",
                   t->nome, escalonabilidade_nome_tipo(t), t->duracao,
                   t->min_intervalo, t->prazo, t->qtde_ocorrencias, t->ingresso);
        } else if (t->tipo == TIPO_APERIODICA) {
            printf("  %-8s %-30s C=%d D=%d (ingresso=%d)\n",
                   t->nome, escalonabilidade_nome_tipo(t), t->duracao,
                   t->prazo, t->ingresso);
        } else {
            printf("  %-8s %-30s C=%d P=%d D=%d (ingresso=%d)\n",
                   t->nome, escalonabilidade_nome_tipo(t), t->duracao,
                   t->periodo, t->prazo, t->ingresso);
        }
    }
    printf("\n");
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        imprimir_uso(argv[0]);
        return 1;
    }

    ModoExecucao modo;
    const char* arquivo;

    if (strcmp(argv[1], "-c") == 0) {
        modo = MODO_COMPLETO;
    } else if (strcmp(argv[1], "-d") == 0) {
        modo = MODO_DEBUG;
    } else {
        imprimir_uso(argv[0]);
        return 1;
    }
    arquivo = argv[2];

    // carrega a configuracao
    char msg_erro[256];
    Configuracao* cfg = carregarConfiguracao(arquivo, msg_erro);
    if (!cfg) {
        printf("Erro ao carregar o arquivo de configuracao: %s\n", msg_erro);
        return 1;
    }

    /*
     * Requisito 3 do projeto B: o teste de escalabilidade e executado ANTES
     * de qualquer tarefa ser aceita. Tarefas que nao cabem no limite sao
     * rejeitadas e o motivo e mostrado ao usuario.
     */
    ResultadoEscalonabilidade res;
    escalonabilidade_avaliar(cfg->tarefas, cfg->qtde_tarefas, &cfg->geral,
                             1, &res);

    imprimir_classificacao(cfg);
    printf("%s", res.relatorio);

    if (res.aceitas == 0) {
        printf("Nenhuma tarefa foi aceita; nao ha o que simular.\n");
        liberarConfiguracao(cfg);
        return 1;
    }

    Simulador sim;
    if (simulador_iniciar(&sim, cfg) != 0) {
        printf("Erro ao inicializar o simulador.\n");
        liberarConfiguracao(cfg);
        return 1;
    }

    if (modo == MODO_COMPLETO) {
        simulador_executar_completo(&sim);
    } else {
        simulador_executar_debug(&sim);
    }

    simulador_liberar(&sim);
    liberarConfiguracao(cfg);
    return 0;
}
