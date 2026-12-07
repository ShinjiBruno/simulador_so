#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../include/parser.h"
#include "../include/evento.h"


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
 *
 * Retorna o numero TOTAL de campos encontrados (pode ser maior que `max`;
 * apenas os `max` primeiros sao guardados). Em `extra` e devolvido o
 * primeiro campo nao vazio alem de `max` (ou NULL), para que o chamador
 * informe o erro em vez de ignorar o conteudo silenciosamente.
 */
static int separar_campos(char* linha, char** campos, int max, char** extra) {
    int n = 0;
    char* p = linha;
    *extra = NULL;

    for (;;) {
        char* token = strchr(p, ';');
        char* f;
        if (token) {
            *token = '\0';
            f = trim(p);
            p = token + 1;
        } else {
            // ultimo campo; pode ser vazio (somente se ';' terminou antes)
            f = trim(p);
            if (*f == '\0') break;
        }
        if (n < max) campos[n] = f;
        else if (!*extra && *f != '\0') *extra = f;
        n++;
        if (!token) break;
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

    /* copia dinamica: a lista de ocorrencias nao tem tamanho maximo */
    char* copia = (char*)malloc(strlen(s) + 1);
    if (!copia) {
        snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
        return 0;
    }
    strcpy(copia, s);

    int cap = 8;
    int n = 0;
    int* vet = (int*)malloc(cap * sizeof(int));
    if (!vet) {
        free(copia);
        snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
        return 0;
    }

    char* p = copia;
    while (p && *p) {
        char* virgula = strchr(p, ',');
        if (virgula) *virgula = '\0';
        char* item = trim(p);
        if (*item == '\0') {
            snprintf(msg_erro, 256,
                     "linha %d: lista_eventos contem um instante vazio "
                     "(verifique virgulas duplicadas ou no final).", nr_linha);
            goto erro;
        }
        if (!eh_inteiro(item) || atoi(item) < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: instante '%s' invalido em lista_eventos; "
                     "use inteiros nao negativos separados por virgula.",
                     nr_linha, item);
            goto erro;
        }
        if (n >= cap) {
            cap *= 2;
            int* novo = (int*)realloc(vet, cap * sizeof(int));
            if (!novo) {
                snprintf(msg_erro, 256, "linha %d: erro de alocacao de memoria.", nr_linha);
                goto erro;
            }
            vet = novo;
        }
        vet[n++] = atoi(item);
        p = virgula ? virgula + 1 : NULL;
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

/*
 * Le uma linha inteira do arquivo, de qualquer tamanho, em um buffer que
 * cresce com realloc. Evita que listas de eventos muito longas sejam
 * quebradas em duas linhas (o que aconteceria com fgets e buffer fixo).
 * Retorno: 1 = linha lida; 0 = fim do arquivo; -1 = falta de memoria.
 */
static int ler_linha(FILE* f, char** buf, size_t* cap) {
    size_t len = 0;
    int c = EOF;

    if (*buf == NULL) {
        *cap = 256;
        *buf = (char*)malloc(*cap);
        if (!*buf) return -1;
    }
    while ((c = fgetc(f)) != EOF) {
        if (len + 1 >= *cap) {
            size_t ncap = *cap * 2;
            char* novo = (char*)realloc(*buf, ncap);
            if (!novo) return -1;
            *buf = novo;
            *cap = ncap;
        }
        if (c == '\n') break;
        (*buf)[len++] = (char)c;
    }
    if (c == EOF && len == 0) return 0;
    (*buf)[len] = '\0';
    return 1;
}

int parser_algoritmo_valido(const char* s, char saida[8]) {
    char up[16];
    if (!s || strlen(s) >= sizeof(up)) return 0;
    strcpy(up, s);
    toUpperCase(up);
    if (strcmp(up, "RM") != 0 && strcmp(up, "EDF") != 0 &&
        strcmp(up, "FCFS") != 0)
        return 0;
    strcpy(saida, up);
    return 1;
}

/*
 * Cor sugerida para tarefas sem cor no arquivo: paleta de cores bem
 * distintas entre si, escolhida pelo indice da tarefa.
 */
static void cor_padrao(int indice, char saida[7]) {
    static const char* paleta[] = {
        "E6194B", "3CB44B", "4363D8", "F58231", "911EB4", "42D4F4",
        "F032E6", "BFEF45", "469990", "9A6324", "800000", "000075"
    };
    int n = (int)(sizeof(paleta) / sizeof(paleta[0]));
    if (indice < 0) indice = 0;
    strcpy(saida, paleta[indice % n]);
}

/* Acrescenta "nome=valor" a lista de padroes aplicados (aviso ao usuario). */
static void anotar_padrao(char* avisos, size_t tam, const char* campo,
                          const char* valor) {
    size_t usado = strlen(avisos);
    if (usado >= tam - 1) return;
    snprintf(avisos + usado, tam - usado, "%s%s=%s", usado ? ", " : "",
             campo, valor);
}

int parser_ler_tarefa(char* linha, TaskControlBlock* t, int indice,
                      char* msg_erro, int nr_linha) {
    char* campos[MAX_PARAMETROS_TAREFA];
    char* extra = NULL;
    char vazio[1] = "";
    char avisos[256] = "";
    char num[32];

    memset(t, 0, sizeof(TaskControlBlock));

    int n = separar_campos(linha, campos, MAX_PARAMETROS_TAREFA, &extra);
    if (extra) {
        snprintf(msg_erro, 256,
                 "linha %d: a tarefa possui mais de %d campos (conteudo extra "
                 "'%s'). Formato: id;cor;ingresso;duracao;periodo;prazo;"
                 "lista_eventos.", nr_linha, MAX_PARAMETROS_TAREFA, extra);
        return 0;
    }
    /* campos omitidos no fim da linha sao tratados como vazios (padrao) */
    for (int k = n; k < MAX_PARAMETROS_TAREFA; k++) campos[k] = vazio;

    // id
    if (*campos[0] == '\0') {
        snprintf(t->nome, TAM_NOME, "T%d", indice + 1);
        anotar_padrao(avisos, sizeof(avisos), "id", t->nome);
    } else {
        if (!eh_nome_valido(campos[0])) {
            snprintf(msg_erro, 256,
                     "linha %d: id da tarefa '%s' invalido (nao use espacos e "
                     "limite a %d caracteres).", nr_linha, campos[0], TAM_NOME - 1);
            return 0;
        }
        strcpy(t->nome, campos[0]);
    }

    int res_serv = identificar_servidor(t->nome, &t->servidor, &t->id);
    if (res_serv < 0) {
        snprintf(msg_erro, 256,
                 "linha %d: id '%s' parece ser de um servidor, mas o sufixo "
                 "nao e um inteiro valido (use BSxx, PSxx, DSxx ou SSxx).",
                 nr_linha, t->nome);
        return 0;
    }
    if (res_serv == 0) t->id = extrair_id_numerico(t->nome);

    // cor
    if (*campos[1] == '\0') {
        cor_padrao(indice, t->cor);
        anotar_padrao(avisos, sizeof(avisos), "cor", t->cor);
    } else if (!eh_cor_valida(campos[1], t->cor)) {
        snprintf(msg_erro, 256,
                 "linha %d: cor '%s' invalida. Use 6 digitos hexadecimais (ex: F0E0D0).",
                 nr_linha, campos[1]);
        return 0;
    }

    // ingresso
    if (*campos[2] == '\0') {
        t->ingresso = PADRAO_INGRESSO;
        snprintf(num, sizeof(num), "%d", t->ingresso);
        anotar_padrao(avisos, sizeof(avisos), "ingresso", num);
    } else {
        if (!eh_inteiro(campos[2])) {
            snprintf(msg_erro, 256,
                     "linha %d: ingresso '%s' nao e valido.", nr_linha, campos[2]);
            return 0;
        }
        t->ingresso = atoi(campos[2]);
        if (t->ingresso < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: ingresso nao pode ser negativo.", nr_linha);
            return 0;
        }
    }

    // duracao
    if (*campos[3] == '\0') {
        t->duracao = PADRAO_DURACAO;
        snprintf(num, sizeof(num), "%d", t->duracao);
        anotar_padrao(avisos, sizeof(avisos), "duracao", num);
    } else {
        if (!eh_inteiro(campos[3])) {
            snprintf(msg_erro, 256,
                     "linha %d: duracao '%s' nao e valida.", nr_linha, campos[3]);
            return 0;
        }
        t->duracao = atoi(campos[3]);
        if (t->duracao <= 0) {
            snprintf(msg_erro, 256,
                     "linha %d: duracao deve ser maior que zero.", nr_linha);
            return 0;
        }
    }

    // periodo
    if (*campos[4] == '\0') {
        t->periodo = PADRAO_PERIODO;
        snprintf(num, sizeof(num), "%d", t->periodo);
        anotar_padrao(avisos, sizeof(avisos), "periodo", num);
    } else {
        if (!eh_inteiro(campos[4])) {
            snprintf(msg_erro, 256,
                     "linha %d: periodo '%s' nao e valido.", nr_linha, campos[4]);
            return 0;
        }
        t->periodo = atoi(campos[4]);
    }

    // prazo (padrao: deadline implicito = periodo / intervalo minimo)
    if (*campos[5] == '\0') {
        t->prazo = (t->periodo > 0) ? t->periodo
                 : (t->periodo < 0) ? -t->periodo : 0;
        snprintf(num, sizeof(num), "%d", t->prazo);
        anotar_padrao(avisos, sizeof(avisos), "prazo", num);
    } else {
        if (!eh_inteiro(campos[5])) {
            snprintf(msg_erro, 256,
                     "linha %d: prazo '%s' nao e valido.", nr_linha, campos[5]);
            return 0;
        }
        t->prazo = atoi(campos[5]);
        if (t->prazo < 0) {
            snprintf(msg_erro, 256,
                     "linha %d: prazo nao pode ser negativo.", nr_linha);
            return 0;
        }
    }

    const char* lista = campos[6];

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
            return 0;
        }
        if (t->duracao > t->periodo) {
            snprintf(msg_erro, 256,
                     "linha %d: capacidade do servidor '%s' (%d) maior que o seu "
                     "periodo (%d).", nr_linha, t->nome, t->duracao, t->periodo);
            return 0;
        }
        if (*lista != '\0') {
            snprintf(msg_erro, 256,
                     "linha %d: o servidor '%s' nao executa codigo proprio e nao "
                     "aceita lista_eventos ('%s').", nr_linha, t->nome, lista);
            return 0;
        }
        t->tipo = TIPO_PERIODICA;
        t->capacidade_max = t->duracao;
    } else if (t->periodo >= 0) {
        t->tipo = (t->periodo > 0) ? TIPO_PERIODICA : TIPO_APERIODICA;
        /* periodicas/aperiodicas: lista de eventos de sincronizacao */
        if (!evento_parse_acoes(lista, t->duracao, &t->acoes, &t->qtde_acoes,
                                msg_erro, nr_linha))
            return 0;
    } else {
        t->tipo = TIPO_ESPORADICA;
        t->min_intervalo = -t->periodo;

        if (!parse_lista_ocorrencias(lista, &t->ocorrencias,
                                     &t->qtde_ocorrencias, msg_erro, nr_linha))
            return 0;

        if (t->qtde_ocorrencias == 0) {
            snprintf(msg_erro, 256,
                     "linha %d: tarefa esporadica '%s' sem ocorrencias em "
                     "lista_eventos (informe os instantes separados por virgula).",
                     nr_linha, t->nome);
            return 0;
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
                free(t->ocorrencias);
                t->ocorrencias = NULL;
                t->qtde_ocorrencias = 0;
                return 0;
            }
        }
    }

    if (avisos[0])
        printf("Aviso: linha %d (tarefa '%s'): campo(s) omitido(s); usando "
               "valor(es) padrao: %s.\n", nr_linha, t->nome, avisos);
    return 1;
}

//como usar fgets, fopen e fscan: https://www.cprogressivo.net/2013/11/Como-ler-arquivos-em-C-As-funcoes-fgetc-fscanf-fgets.html

/*
 * Le a primeira linha (parametros gerais). Campos vazios ou omitidos
 * recebem os valores padrao (requisito 3.2), com aviso ao usuario.
 */
static int ler_parametros_gerais(char* l, ParametrosGerais* g, char* msg_erro,
                                 int nr_linha) {
    char* campos[MAX_PARAMETROS_GERAIS];
    char* extra = NULL;
    char vazio[1] = "";
    char avisos[128] = "";
    char num[32];

    int n = separar_campos(l, campos, MAX_PARAMETROS_GERAIS, &extra);
    if (extra) {
        snprintf(msg_erro, 256,
                 "linha %d: parametros gerais devem ter 3 campos "
                 "(algoritmo;quantum;qtde_cpus), mas ha conteudo extra '%s'.",
                 nr_linha, extra);
        return 0;
    }
    for (int k = n; k < MAX_PARAMETROS_GERAIS; k++) campos[k] = vazio;

    if (*campos[0] == '\0') {
        strcpy(g->algoritmo, PADRAO_ALGORITMO);
        anotar_padrao(avisos, sizeof(avisos), "algoritmo", g->algoritmo);
    } else if (!parser_algoritmo_valido(campos[0], g->algoritmo)) {
        snprintf(msg_erro, 256,
                 "linha %d: algoritmo de escalonamento '%s' desconhecido. "
                 "Use RM, EDF ou FCFS.", nr_linha, campos[0]);
        return 0;
    }

    if (*campos[1] == '\0') {
        g->quantum = PADRAO_QUANTUM;
        snprintf(num, sizeof(num), "%d", g->quantum);
        anotar_padrao(avisos, sizeof(avisos), "quantum", num);
    } else {
        if (!eh_inteiro(campos[1])) {
            snprintf(msg_erro, 256,
                     "linha %d: quantum '%s' nao e um numero valido.",
                     nr_linha, campos[1]);
            return 0;
        }
        g->quantum = atoi(campos[1]);
        if (g->quantum <= 0) {
            snprintf(msg_erro, 256,
                     "linha %d: quantum deve ser maior que zero (informado %d).",
                     nr_linha, g->quantum);
            return 0;
        }
    }

    if (*campos[2] == '\0') {
        g->qtde_cpus = PADRAO_QTDE_CPUS;
        snprintf(num, sizeof(num), "%d", g->qtde_cpus);
        anotar_padrao(avisos, sizeof(avisos), "qtde_cpus", num);
    } else {
        if (!eh_inteiro(campos[2])) {
            snprintf(msg_erro, 256,
                     "linha %d: quantidade de CPUs '%s' nao e um numero valido.",
                     nr_linha, campos[2]);
            return 0;
        }
        g->qtde_cpus = atoi(campos[2]);
        if (g->qtde_cpus < 1) {
            snprintf(msg_erro, 256,
                     "linha %d: quantidade de CPUs deve ser >= 1 (informado %d).",
                     nr_linha, g->qtde_cpus);
            return 0;
        }
    }

    if (avisos[0])
        printf("Aviso: linha %d (parametros gerais): campo(s) omitido(s); "
               "usando valor(es) padrao: %s.\n", nr_linha, avisos);
    return 1;
}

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

    /*
     * Requisito 3.3.1: nao ha limite maximo de tarefas. O vetor comeca
     * pequeno e dobra de tamanho (realloc) sempre que fica cheio.
     */
    int cap_tarefas = 16;
    cfg->tarefas = (TaskControlBlock*)calloc(cap_tarefas, sizeof(TaskControlBlock));
    if (!cfg->tarefas) {
        snprintf(msg_erro, 256, "erro de alocacao de memoria para tarefas.");
        fclose(f);
        free(cfg);
        return NULL;
    }

    char* linha = NULL;
    size_t cap_linha = 0;
    int nr_linha = 0;
    int tem_geral = 0;
    int r;

    while ((r = ler_linha(f, &linha, &cap_linha)) == 1) {
        nr_linha++;

        linha[strcspn(linha, "\r\n")] = '\0';

        /* remove o BOM UTF-8 que alguns editores do Windows gravam no inicio */
        if (nr_linha == 1 && (unsigned char)linha[0] == 0xEF &&
            (unsigned char)linha[1] == 0xBB && (unsigned char)linha[2] == 0xBF) {
            memmove(linha, linha + 3, strlen(linha + 3) + 1);
        }

        char* l = trim(linha);
        if (*l == '\0') continue;

        if (!tem_geral) {
            //primeira linha: parametros gerais
            if (!ler_parametros_gerais(l, &cfg->geral, msg_erro, nr_linha))
                goto erro;
            tem_geral = 1;
            continue;
        }

        // demais linhas: uma tarefa (ou servidor) por linha
        if (cfg->qtde_tarefas >= cap_tarefas) {
            int ncap = cap_tarefas * 2;
            TaskControlBlock* novo = (TaskControlBlock*)realloc(
                cfg->tarefas, ncap * sizeof(TaskControlBlock));
            if (!novo) {
                snprintf(msg_erro, 256,
                         "linha %d: memoria insuficiente para %d tarefas.",
                         nr_linha, ncap);
                goto erro;
            }
            cfg->tarefas = novo;
            cap_tarefas = ncap;
        }

        TaskControlBlock* t = &cfg->tarefas[cfg->qtde_tarefas];
        if (!parser_ler_tarefa(l, t, cfg->qtde_tarefas, msg_erro, nr_linha)) {
            /* parser_ler_tarefa pode ter alocado listas antes do erro */
            free(t->ocorrencias);
            free(t->acoes);
            goto erro;
        }

        // IDs devem ser unicos ignorando maiusculas/minusculas (requisito 3.3.2)
        for (int k = 0; k < cfg->qtde_tarefas; k++) {
            if (nomes_iguais(cfg->tarefas[k].nome, t->nome)) {
                snprintf(msg_erro, 256,
                         "linha %d: id '%s' duplicado (o id '%s' ja foi usado; "
                         "ids nao diferenciam maiusculas de minusculas).",
                         nr_linha, t->nome, cfg->tarefas[k].nome);
                free(t->ocorrencias);
                free(t->acoes);
                goto erro;
            }
        }

        cfg->qtde_tarefas++;
    }

    if (r < 0) {
        snprintf(msg_erro, 256, "memoria insuficiente para ler a linha %d.",
                 nr_linha + 1);
        goto erro;
    }

    free(linha);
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
    free(linha);
    fclose(f);
    liberarConfiguracao(cfg);
    return NULL;
}

void liberarConfiguracao(Configuracao* cfg) {
    if (!cfg) return;
    if (cfg->tarefas) {
        for (int i = 0; i < cfg->qtde_tarefas; i++) {
            free(cfg->tarefas[i].ocorrencias);
            free(cfg->tarefas[i].acoes);
        }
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
