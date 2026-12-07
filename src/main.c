#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../include/simulador.h"
#include "../include/parser.h"
#include "../include/escalonabilidade.h"

/*
 * Ponto de entrada do simulador.
 *
 * Fluxo: le a linha de comando -> carrega o arquivo de configuracao (com
 * valores padrao para campos omitidos) -> aplica sobrescritas da linha de
 * comando -> executa o teste de escalonabilidade (rejeitando tarefas antes
 * de entrarem no sistema) -> roda a simulacao no modo escolhido.
 *
 * Precedencia dos parametros (requisito 3.2): padrao < arquivo < linha de
 * comando < comando 'config' do debugger (durante a execucao).
 */

static void imprimir_uso(const char* prog) {
    printf("Uso: %s [-c | -d] [-a algoritmo] [-q quantum] [-n cpus] "
           "[-o saida.svg] <arquivo de configuracao>\n", prog);
    printf("  -c  execucao completa (padrao)   -d  passo-a-passo (debugger)\n");
    printf("  -a/-q/-n sobrescrevem a 1a linha do arquivo; valores padrao: "
           "algoritmo=%s quantum=%d cpus=%d\n", PADRAO_ALGORITMO,
           PADRAO_QUANTUM, PADRAO_QTDE_CPUS);
    printf("  -o  arquivo do grafico de Gantt (padrao: gantt.svg)\n");
    printf("  Padroes de tarefa (campo vazio/omitido): ingresso=%d duracao=%d "
           "periodo=%d prazo=periodo, cor da paleta, id=T<n>\n",
           PADRAO_INGRESSO, PADRAO_DURACAO, PADRAO_PERIODO);
}

/* Converte texto em inteiro positivo; retorna 0 se invalido. */
static int ler_positivo(const char* s, int* saida) {
    if (!s || !*s) return 0;
    for (const char* p = s; *p; p++)
        if (!isdigit((unsigned char)*p)) return 0;
    *saida = atoi(s);
    return *saida > 0;
}

/* Lista os eventos de sincronizacao da tarefa (se houver) e quebra a linha. */
static void imprimir_eventos(const TaskControlBlock* t) {
    if (t->qtde_acoes > 0) {
        printf(" eventos:");
        for (int k = 0; k < t->qtde_acoes; k++) {
            char d[32];
            evento_formatar_acao(&t->acoes[k], d, sizeof(d));
            printf(" %s", d);
        }
    }
    printf("\n");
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
            printf("  %-8s %-30s C=%d D=%d (ingresso=%d)",
                   t->nome, escalonabilidade_nome_tipo(t), t->duracao,
                   t->prazo, t->ingresso);
            imprimir_eventos(t);
        } else {
            printf("  %-8s %-30s C=%d P=%d D=%d (ingresso=%d)",
                   t->nome, escalonabilidade_nome_tipo(t), t->duracao,
                   t->periodo, t->prazo, t->ingresso);
            imprimir_eventos(t);
        }
    }
    printf("\n");
}

int main(int argc, char* argv[]) {
    ModoExecucao modo = MODO_COMPLETO; // padrao: execucao completa
    const char* arquivo = NULL;
    const char* saida = "gantt.svg";
    const char* opt_alg = NULL;
    int opt_quantum = 0, opt_cpus = 0;

    /* opcoes podem vir em qualquer ordem; o unico argumento livre e o arquivo */
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        int tem_valor = (i + 1 < argc);
        if (strcmp(a, "-c") == 0) {
            modo = MODO_COMPLETO;
        } else if (strcmp(a, "-d") == 0) {
            modo = MODO_DEBUG;
        } else if (strcmp(a, "-a") == 0 && tem_valor) {
            opt_alg = argv[++i];
        } else if (strcmp(a, "-q") == 0 && tem_valor) {
            if (!ler_positivo(argv[++i], &opt_quantum)) {
                printf("Erro: quantum '%s' invalido (use um inteiro > 0).\n", argv[i]);
                return 1;
            }
        } else if (strcmp(a, "-n") == 0 && tem_valor) {
            if (!ler_positivo(argv[++i], &opt_cpus)) {
                printf("Erro: quantidade de CPUs '%s' invalida (use um inteiro >= 1).\n",
                       argv[i]);
                return 1;
            }
        } else if (strcmp(a, "-o") == 0 && tem_valor) {
            saida = argv[++i];
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            imprimir_uso(argv[0]);
            return 0;
        } else if (a[0] == '-' && a[1] != '\0') {
            printf("Erro: opcao '%s' desconhecida ou sem valor.\n", a);
            imprimir_uso(argv[0]);
            return 1;
        } else if (!arquivo) {
            arquivo = a;
        } else {
            printf("Erro: mais de um arquivo de configuracao informado "
                   "('%s' e '%s').\n", arquivo, a);
            return 1;
        }
    }
    if (!arquivo) {
        imprimir_uso(argv[0]);
        return 1;
    }

    // carrega a configuracao
    char msg_erro[256];
    Configuracao* cfg = carregarConfiguracao(arquivo, msg_erro);
    if (!cfg) {
        printf("Erro ao carregar o arquivo de configuracao: %s\n", msg_erro);
        return 1;
    }

    /* sobrescritas da linha de comando (antes do teste e da simulacao) */
    if (opt_alg) {
        char alg[8];
        if (!parser_algoritmo_valido(opt_alg, alg)) {
            printf("Erro: algoritmo '%s' desconhecido. Use RM, EDF ou FCFS.\n", opt_alg);
            liberarConfiguracao(cfg);
            return 1;
        }
        printf("Algoritmo do arquivo (%s) sobrescrito por %s.\n",
               cfg->geral.algoritmo, alg);
        strcpy(cfg->geral.algoritmo, alg);
    }
    if (opt_quantum) {
        printf("Quantum do arquivo (%d) sobrescrito por %d.\n",
               cfg->geral.quantum, opt_quantum);
        cfg->geral.quantum = opt_quantum;
    }
    if (opt_cpus) {
        printf("Quantidade de CPUs do arquivo (%d) sobrescrita por %d.\n",
               cfg->geral.qtde_cpus, opt_cpus);
        cfg->geral.qtde_cpus = opt_cpus;
    }
    printf("Configuracao: algoritmo=%s quantum=%d cpus=%d\n",
           cfg->geral.algoritmo, cfg->geral.quantum, cfg->geral.qtde_cpus);

    /*
     * Requisito 3 do projeto B: o teste de escalabilidade e executado ANTES
     * de qualquer tarefa ser aceita. Tarefas que nao cabem no limite sao
     * rejeitadas, o motivo e mostrado ao usuario e elas nao entram na
     * simulacao (nem no Gantt).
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
    sim.arquivo_gantt = saida;

    if (modo == MODO_COMPLETO) {
        simulador_executar_completo(&sim);
    } else {
        simulador_executar_debug(&sim);
    }

    simulador_liberar(&sim);
    liberarConfiguracao(cfg);
    return 0;
}
