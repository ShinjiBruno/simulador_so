#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../include/parser.h"


static void toUpperCase(char* s) {
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

static char* trim(char* s) {
    char* fim;
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    fim = s + strlen(s) - 1;
    while (fim > s && isspace((unsigned char)*fim)) *fim-- = '\0';
    return s;
}

/*
 * Separa uma linha pelos ';'. A linha pode ou nao terminar com ';' (nesse
 * caso o ultimo campo vazio e simplesmente descartado), conforme requisito
 * 3.3.3. Campos vazios intermediarios sao mantidos para que o numero de
 * campos seja validado corretamente.
 */
static int separar_campos(char* linha, char** campos, int max) {
    int n = 0;
    char* p = linha;

    while (n < max) {
        char* token = strchr(p, ';');
        if (token) {
            *token = '\0';
            campos[n++] = trim(p);
            p = token + 1;
        } else {
            // ultimo campo; pode ser vazio (somente se ';' terminou antes)
            char* f = trim(p);
            if (*f != '\0') campos[n++] = f;
            break;
        }
    }
    return n;
}

static int eh_inteiro(const char* s) {
    if (s == NULL || *s == '\0') return 0;
    if (*s == '-' || *s == '+') s++;
    if (*s == '\0') return 0;
    for (; *s; s++)
        if (!isdigit((unsigned char)*s)) return 0;
    return 1;
}

/* Nome de ID valido: nao vazio, sem espacos e sem ';' (ja removido). */
static int eh_nome_valido(const char* s) {
    if (s == NULL || *s == '\0') return 0;
    if (strlen(s) >= TAM_NOME) return 0;
    for (; *s; s++)
        if (isspace((unsigned char)*s)) return 0;
    return 1;
}

static int eh_cor_valida(const char* s, char* saida) {
    if (s == NULL || strlen(s) != 6) return 0;
    for (int i = 0; i < 6; i++)
        if (!isxdigit((unsigned char)s[i])) return 0;
    if (saida) {
        strncpy(saida, s, 6);
        saida[6] = '\0';
    }
    return 1;
}

/* Compara dois nomes sem diferenciar maiusculas/minusculas. */
static int nomes_iguais(const char* a, const char* b) {
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

/*
 * Extrai a parte numerica do ID (primeira sequencia de digitos). IDs como
 * "t01", "esp02", "A01" ou "15" sao aceitos; o numero e usado apenas para
 * ordenar as linhas do Gantt (requisito 2.5 do projeto A). Quando nao ha
 * digitos, o ID numerico e 0 e a ordenacao usa o nome.
 */
static int extrair_id_numerico(const char* nome) {
    const char* p = nome;
    while (*p && !isdigit((unsigned char)*p)) p++;
    if (*p == '\0') return 0;
    return atoi(p);
}

/*
 * Identifica o tipo de servidor pelo prefixo do ID (BS, PS, DS ou SS),
 * conforme requisito 2 do projeto B. Se o nome comecar por um desses
 * prefixos, o restante deve ser um inteiro (ex.: "SS01", "ps2").
 *
 * Retorno: 0 = ID comum; 1 = servidor identificado; -1 = prefixo de servidor
 * com sufixo invalido.
 */
static int identificar_servidor(const char* nome, TipoServidor* tipo, int* id) {
    char up[TAM_NOME];
    strncpy(up, nome, TAM_NOME - 1);
    up[TAM_NOME - 1] = '\0';
    toUpperCase(up);

    TipoServidor t = SERV_NENHUM;
    if (strncmp(up, "BS", 2) == 0)      t = SERV_BACKGROUND;
    else if (strncmp(up, "PS", 2) == 0) t = SERV_POLLING;
    else if (strncmp(up, "DS", 2) == 0) t = SERV_DEFERRABLE;
    else if (strncmp(up, "SS", 2) == 0) t = SERV_ESPORADICO;

    if (t == SERV_NENHUM) return 0;

    if (!eh_inteiro(up + 2)) return -1;
    *tipo = t;
    *id = atoi(up + 2);
    if (*id < 0) return -1; // numero do servidor deve ser nao negativo
    return 1;
}

/*
 * Converte a lista "instante01,instante02,..." em um vetor de inteiros.
 * Os instantes sao relativos ao ingresso da tarefa e devem ser nao
 * negativos. A lista pode ser vazia (retorna 0 ocorrencias).
 */
static int parse_lista_ocorrencias(const char* s, int** saida, int* qtde,
                                   char* msg_erro, int nr_linha) {
    *saida = NULL;
    *qtde = 0;
    if (s == NULL || *s == '\0') return 1;

    char copia[MAX_LINHA];
    strncpy(copia, s, sizeof(copia) - 1);
    copia[sizeof(copia) - 1] = '\0';

    int cap = 8;
    int n = 0;
    int* vet = (int*)malloc(cap * sizeof(int));
    if (!vet) {
        snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
        return 0;
    }

    char* p = copia;
    while (p && *p) {
        char* virgula = strchr(p, ',');
        if (virgula) *virgula = '\0';
        char* item = trim(p);
        if (*item == '\0') {
            free(vet);
            snprintf(msg_erro, 256,
                     "linha %d: lista_eventos contem um instante vazio "
                     "(verifique virgulas duplicadas ou no final).", nr_linha);
            return 0;
        }
        if (!eh_inteiro(item) || atoi(item) < 0) {
            free(vet);
            snprintf(msg_erro, 256,
                     "linha %d: instante '%s' invalido em lista_eventos; "
                     "use inteiros nao negativos separados por virgula.",
                     nr_linha, item);
            return 0;
        }
        if (n >= cap) {
            cap *= 2;
            int* novo = (int*)realloc(vet, cap * sizeof(int));
            if (!novo) {
                free(vet);
                snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
                return 0;
            }
            vet = novo;
        }
        vet[n++] = atoi(item);
        p = virgula ? virgula + 1 : NULL;
    }

    if (n == 0) {
        free(vet);
        return 1;
    }
    *saida = vet;
    *qtde = n;
    return 1;
}

//como usar fgets, fopen e fscan: https://www.cprogressivo.net/2013/11/Como-ler-arquivos-em-C-As-funcoes-fgetc-fscanf-fgets.html

Configuracao* carregarConfiguracao(const char* caminho, char* msg_erro) {
    FILE* f = fopen(caminho, "r");
    if (!f) {
        snprintf(msg_erro, 256,
                 "nao foi possivel abrir o arquivo '%s'.", caminho);
        return NULL;
    }

    Configuracao* cfg = (Configuracao*)calloc(1, sizeof(Configuracao));
    if (!cfg) {
        snprintf(msg_erro, 256, "erro de alocacao de memoria.");
        fclose(f);
        return NULL;
    }

    cfg->tarefas = (TaskControlBlock*)calloc(MAX_TAREFAS, sizeof(TaskControlBlock));
    if (!cfg->tarefas) {
        snprintf(msg_erro, 256, "erro de alocacao de memoria para tarefas.");
        fclose(f);
        free(cfg);
        return NULL;
    }

    char linha[MAX_LINHA];
    int nr_linha = 0;
    int tem_geral = 0;

    while (fgets(linha, sizeof(linha), f)) {
        nr_linha++;

        linha[strcspn(linha, "\r\n")] = '\0';

        /* remove o BOM UTF-8 que alguns editores do Windows gravam no inicio */
        if (nr_linha == 1 && (unsigned char)linha[0] == 0xEF &&
            (unsigned char)linha[1] == 0xBB && (unsigned char)linha[2] == 0xBF) {
            memmove(linha, linha + 3, strlen(linha + 3) + 1);
        }

        char* l = trim(linha);
        if (*l == '\0') continue;

        char* campos[MAX_PARAMETROS_TAREFA];
        int n = separar_campos(l, campos, MAX_PARAMETROS_TAREFA);

        if (!tem_geral) {
            //primeira linha: parametros gerai
            if (n < 3) {
                snprintf(msg_erro, 256,
                         "linha %d: parametros gerais devem ter 3 campos "
                         "(algoritmo;quantum;qtde_cpus), mas foram encontrados %d.",
                         nr_linha, n);
                goto erro;
            }

            toUpperCase(campos[0]);
            if (strcmp(campos[0], "RM") == 0) {
                strcpy(cfg->geral.algoritmo, "RM");
            } else if (strcmp(campos[0], "EDF") == 0) {
                strcpy(cfg->geral.algoritmo, "EDF");
            } else if(strcmp(campos[0], "FCFS") == 0) {
                strcpy(cfg->geral.algoritmo, "FCFS");
            } else {
                snprintf(msg_erro, 256,
                         "linha %d: algoritmo de escalonamento '%s' desconhecido. "
                         "Use RM, EDF ou FCFS.", nr_linha, campos[0]);
                goto erro;
            }

            if (!eh_inteiro(campos[1])) {
                snprintf(msg_erro, 256,
                         "linha %d: quantum '%s' nao e um numero valido.",
                         nr_linha, campos[1]);
                goto erro;
            }
            cfg->geral.quantum = atoi(campos[1]);
            if (cfg->geral.quantum <= 0) {
                snprintf(msg_erro, 256,
                         "linha %d: quantum deve ser maior que zero (informado %d).",
                         nr_linha, cfg->geral.quantum);
                goto erro;
            }

            if (!eh_inteiro(campos[2])) {
                snprintf(msg_erro, 256,
                         "linha %d: quantidade de CPUs '%s' nao e um numero valido.",
                         nr_linha, campos[2]);
                goto erro;
            }
            cfg->geral.qtde_cpus = atoi(campos[2]);
            if (cfg->geral.qtde_cpus < 1) {
                snprintf(msg_erro, 256,
                         "linha %d: quantidade de CPUs deve ser >= 1 (informado %d).",
                         nr_linha, cfg->geral.qtde_cpus);
                goto erro;
            }

            tem_geral = 1;
            continue;
        }

        // demais linhas: uma tarefa (ou servidor) por linha
        if (n < 6) {
            snprintf(msg_erro, 256,
                     "linha %d: tarefa deve ter pelo menos 6 campos "
                     "(id;cor;ingresso;duracao;periodo;prazo), mas foram encontrados %d.",
                     nr_linha, n);
            goto erro;
        }

        if (cfg->qtde_tarefas >= MAX_TAREFAS) {
            snprintf(msg_erro, 256,
                     "excedeu o limite de %d tarefas suportadas.", MAX_TAREFAS);
            goto erro;
        }

        TaskControlBlock* t = &cfg->tarefas[cfg->qtde_tarefas];
        memset(t, 0, sizeof(TaskControlBlock));

        if (!eh_nome_valido(campos[0])) {
            snprintf(msg_erro, 256,
                     "linha %d: id da tarefa '%s' invalido (nao use espacos e "
                     "limite a %d caracteres).", nr_linha, campos[0], TAM_NOME - 1);
            goto erro;
        }
        strcpy(t->nome, campos[0]);

        // IDs devem ser unicos ignorando maiusculas/minusculas (requisito 3.3.2)
        for (int k = 0; k < cfg->qtde_tarefas; k++) {
            if (nomes_iguais(cfg->tarefas[k].nome, t->nome)) {
                snprintf(msg_erro, 256,
                         "linha %d: id '%s' duplicado (o id '%s' ja foi usado; "
                         "ids nao diferenciam maiusculas de minusculas).",
                         nr_linha, campos[0], cfg->tarefas[k].nome);
                goto erro;
            }
        }

        int res_serv = identificar_servidor(t->nome, &t->servidor, &t->id);
        if (res_serv < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: id '%s' parece ser de um servidor, mas o sufixo "
                     "nao e um inteiro valido (use BSxx, PSxx, DSxx ou SSxx).",
                     nr_linha, campos[0]);
            goto erro;
        }
        if (res_serv == 0) t->id = extrair_id_numerico(t->nome);

        char cor[7];
        if (!eh_cor_valida(campos[1], cor)) {
            snprintf(msg_erro, 256,
                     "linha %d: cor '%s' invalida. Use 6 digitos hexadecimais (ex: F0E0D0).",
                     nr_linha, campos[1]);
            goto erro;
        }
        strcpy(t->cor, cor);

        if (!eh_inteiro(campos[2])) {
            snprintf(msg_erro, 256,
                     "linha %d: ingresso '%s' nao e valido.", nr_linha, campos[2]);
            goto erro;
        }
        t->ingresso = atoi(campos[2]);
        if (t->ingresso < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: ingresso nao pode ser negativo.", nr_linha);
            goto erro;
        }

        if (!eh_inteiro(campos[3])) {
            snprintf(msg_erro, 256,
                     "linha %d: duracao '%s' nao e valida.", nr_linha, campos[3]);
            goto erro;
        }
        t->duracao = atoi(campos[3]);
        if (t->duracao <= 0) {
            snprintf(msg_erro, 256,
                     "linha %d: duracao deve ser maior que zero.", nr_linha);
            goto erro;
        }

        if (!eh_inteiro(campos[4])) {
            snprintf(msg_erro, 256,
                     "linha %d: periodo '%s' nao e valido.", nr_linha, campos[4]);
            goto erro;
        }
        t->periodo = atoi(campos[4]);

        if (!eh_inteiro(campos[5])) {
            snprintf(msg_erro, 256,
                     "linha %d: prazo '%s' nao e valido.", nr_linha, campos[5]);
            goto erro;
        }
        t->prazo = atoi(campos[5]);
        if (t->prazo < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: prazo nao pode ser negativo.", nr_linha);
            goto erro;
        }

        /*
         * Classificacao da tarefa. Servidores sao sempre periodicos
         * (requisito 2 do projeto B). Para tarefas comuns:
         *   periodo > 0 -> periodica
         *   periodo = 0 -> aperiodica
         *   periodo < 0 -> esporadica (|periodo| = intervalo minimo)
         */
        if (t->servidor != SERV_NENHUM) {
            if (t->periodo <= 0) {
                snprintf(msg_erro, 256,
                         "linha %d: o servidor '%s' deve ser uma tarefa periodica "
                         "(periodo > 0).", nr_linha, t->nome);
                goto erro;
            }
            if (t->duracao > t->periodo) {
                snprintf(msg_erro, 256,
                         "linha %d: capacidade do servidor '%s' (%d) maior que o seu "
                         "periodo (%d).", nr_linha, t->nome, t->duracao, t->periodo);
                goto erro;
            }
            t->tipo = TIPO_PERIODICA;
            t->capacidade_max = t->duracao;
        } else if (t->periodo > 0) {
            t->tipo = TIPO_PERIODICA;
        } else if (t->periodo == 0) {
            t->tipo = TIPO_APERIODICA;
        } else {
            t->tipo = TIPO_ESPORADICA;
            t->min_intervalo = -t->periodo;

            const char* lista = (n >= 7) ? campos[6] : "";
            if (!parse_lista_ocorrencias(lista, &t->ocorrencias,
                                         &t->qtde_ocorrencias, msg_erro, nr_linha))
                goto erro;

            if (t->qtde_ocorrencias == 0) {
                snprintf(msg_erro, 256,
                         "linha %d: tarefa esporadica '%s' sem ocorrencias em "
                         "lista_eventos (informe os instantes separados por virgula).",
                         nr_linha, t->nome);
                goto erro;
            }

            /*
             * Requisito 1.3 do projeto B: verificar, ja na leitura, o
             * intervalo minimo entre duas ocorrencias consecutivas.
             */
            for (int k = 1; k < t->qtde_ocorrencias; k++) {
                int delta = t->ocorrencias[k] - t->ocorrencias[k - 1];
                if (delta < t->min_intervalo) {
                    snprintf(msg_erro, 256,
                             "linha %d: tarefa esporadica '%s' viola o intervalo "
                             "minimo de %d ticks entre as ocorrencias %d e %d "
                             "(diferenca = %d).", nr_linha, t->nome,
                             t->min_intervalo, t->ocorrencias[k - 1],
                             t->ocorrencias[k], delta);
                    goto erro;
                }
            }
        }

        cfg->qtde_tarefas++;
    }

    fclose(f);

    if (!tem_geral) {
        snprintf(msg_erro, 256,
                 "arquivo vazio ou sem nenhuma linha valida de configuracao.");
        liberarConfiguracao(cfg);
        return NULL;
    }

    if (cfg->qtde_tarefas == 0) {
        snprintf(msg_erro, 256, "nenhuma tarefa definida no arquivo.");
        liberarConfiguracao(cfg);
        return NULL;
    }

    //ordena
    quicksort_tarefas(cfg->tarefas, 0, cfg->qtde_tarefas - 1);

    return cfg;

erro:
    /*
     * A tarefa em construcao ainda nao entrou em cfg->qtde_tarefas; se a
     * lista de ocorrencias dela ja foi alocada, libera aqui para nao vazar
     * memoria em caso de erro de validacao.
     */
    if (cfg->tarefas && cfg->qtde_tarefas < MAX_TAREFAS)
        free(cfg->tarefas[cfg->qtde_tarefas].ocorrencias);
    fclose(f);
    liberarConfiguracao(cfg);
    return NULL;
}

void liberarConfiguracao(Configuracao* cfg) {
    if (!cfg) return;
    if (cfg->tarefas) {
        for (int i = 0; i < cfg->qtde_tarefas; i++)
            free(cfg->tarefas[i].ocorrencias);
    }
    free(cfg->tarefas);
    free(cfg);
}


/*
 * Ordena as tarefas pelo ID numerico e, em caso de empate, pelo nome
 * (sem diferenciar maiusculas/minusculas). Essa ordem e usada tambem no
 * eixo Y do Gantt (IDs menores mais proximos do eixo X).
 */
static int compara_ordem(const TaskControlBlock* a, const TaskControlBlock* b) {
    if (a->id != b->id) return (a->id < b->id) ? -1 : 1;
    const char* pa = a->nome;
    const char* pb = b->nome;
    while (*pa && *pb) {
        int ca = toupper((unsigned char)*pa);
        int cb = toupper((unsigned char)*pb);
        if (ca != cb) return (ca < cb) ? -1 : 1;
        pa++; pb++;
    }
    if (*pa == *pb) return 0;
    return (*pa == '\0') ? -1 : 1;
}

//implementacao do quicksort pra ordenar tarefas pelo id
void swap(TaskControlBlock *a, TaskControlBlock *b) {
    TaskControlBlock temp = *a;
    *a = *b;
    *b = temp;
}

int particionar(TaskControlBlock arr[], int baixo, int alto) {
    TaskControlBlock* pivo = &arr[alto];
    int i = baixo - 1;

    for (int j = baixo; j < alto; j++) {
        if (compara_ordem(&arr[j], pivo) <= 0) {
            i++;
            swap(&arr[i], &arr[j]);
        }
    }
    swap(&arr[i + 1], &arr[alto]);
    return i + 1;
}

void quicksort_tarefas(TaskControlBlock tarefas[], int inicio, int fim) {
    if (inicio < fim) {
        int p_index = particionar(tarefas, inicio, fim);
        quicksort_tarefas(tarefas, inicio, p_index - 1);
        quicksort_tarefas(tarefas, p_index + 1, fim);
    }
}
