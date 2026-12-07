#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../include/gantt.h"
#include "../include/escalonador.h"

/*
 * -----------------------------------------------------------------------------
 * Diagrama de Gantt em SVG
 * -----------------------------------------------------------------------------
 * O grafico desenhado aqui segue o seguinte layout:
 *
 *   - eixo horizontal (X): relogio global da simulacao, medido em ticks;
 *   - eixo vertical   (Y): as tarefas do sistema, ordenadas do ID mais baixo
 *     (mais proximo do eixo X, na parte de baixo) para o ID mais alto (acima);
 *   - uma faixa extra no topo mostra, para cada CPU, os periodos em que ela
 *     esteve desligada por ociosidade (requisito de "mostrar o tempo em que o
 *     processador ficou desligado");
 *   - eventos importantes (chegada, termino, prazo perdido, sorteio,
 *     desligamento de CPU, preempcao por quantum e reabastecimento do SS) sao
 *     indicados com elementos graficos distintos, explicados em uma legenda;
 *   - servidores executando usam hachura; tarefas aperi./espor. executando
 *     usam a cor da tarefa com linhas claras e borda tracejada (projeto B).
 *
 * As cores/estados de cada tique sao recuperados dos snapshots armazenados em
 * sim->historico (um por tick). Cada snapshot guarda o estado completo de todas
 * as tarefas e das CPUs no inicio daquele tick, permitindo reconstruir o
 * diagrama final e, no modo debug, o diagrama parcial ate o tick atual.
 * -----------------------------------------------------------------------------
 */

// Converte uma cor "RRGGBB" (hexadecimal de 6 digitos) nos canais RGB. 
static void hex_para_rgb(const char* cor6, int* r, int* g, int* b) {
    unsigned int v = (unsigned int)strtoul(cor6, NULL, 16);
    *r = (int)((v >> 16) & 0xFF);
    *g = (int)((v >> 8) & 0xFF);
    *b = (int)(v & 0xFF);
}

// Monta "#RRGGBB" a partir do campo cor da tarefa.
static void cor_css(const char* cor6, char* saida) {
    saida[0] = '#';
    memcpy(saida + 1, cor6, 6);
    saida[7] = '\0';
}

/* Escreve um texto no SVG escapando os caracteres reservados de XML. */
static void escrever_texto_xml(FILE* f, const char* s) {
    for (; *s; s++) {
        switch (*s) {
            case '&':  fputs("&amp;", f);  break;
            case '<':  fputs("&lt;", f);   break;
            case '>':  fputs("&gt;", f);   break;
            case '"':  fputs("&quot;", f); break;
            case '\'': fputs("&apos;", f); break;
            default:   fputc(*s, f);       break;
        }
    }
}

/*
 * Escolhe a cor do texto desenhado sobre um retangulo de execucao (o numero da
 * CPU). Usa a luminancia do fundo para garantir contraste (texto preto sobre
 * cores claras e branco sobre cores escuras).
 */
static const char* cor_texto(const char* cor6) {
    int r, g, b;
    hex_para_rgb(cor6, &r, &g, &b);
    double lum = 0.299 * r + 0.587 * g + 0.114 * b;
    return lum > 150.0 ? "#000000" : "#ffffff";
}

/*
 * Define quantos pixels de largura cada tick ocupa. Para simulacoes longas a
 * largura por tick e reduzida para que o arquivo continue navegavel, sem
 * impor um limite maximo de tempo de simulacao.
 */
static double largura_tick(int max_tick) {
    if (max_tick <= 50)   return 24.0;
    if (max_tick <= 200)  return 12.0;
    if (max_tick <= 1000) return 6.0;
    if (max_tick <= 5000) return 3.0;
    return 2.0;
}

/*
 * Estado da CPU `c` em uma fatia do historico. Retorna a tarefa executando
 * (-1 se nenhuma) e em *desl: 1 = desligada, 0 = ligada, -1 = a CPU nao
 * existia nessa fatia (quantidade de CPUs alterada no debug).
 */
static int cpu_na_fatia(const SnapshotSistema* s, int c, int* desl) {
    if (c >= s->geral.qtde_cpus) { *desl = -1; return -1; }
    *desl = (s->cpu_ligada[c] == 0);
    return *desl ? -1 : s->cpu_tarefa[c];
}

/* Posicao X do inicio do tick `t`. */
static double x_tick(int t, double x0, double cw) {
    return x0 + t * cw;
}

/*
 * Posicao X de um evento no tick `t`. Os eventos de chegada/deadline/sorteio/
 * desligamento ocorrem no inicio do tick; ja o termino (FIM) e registrado ao
 * final do ultimo tick de execucao da tarefa, portanto e desenhado no fim do
 * intervalo [t, t+1).
 */
static double x_evento(int t, TipoEvento tipo, double x0, double cw) {
    double base = x0 + t * cw;
    /* termino e preempcao por quantum ocorrem ao fim do tick */
    if (tipo == EVT_FIM || tipo == EVT_QUANTUM) base += cw;
    return base;
}

/*
 * Monta um vetor `linha` que mapeia o indice do vetor de tarefas para a linha
 * ocupada no grafico (0 = linha de baixo, mais proxima do eixo X). A linha 0
 * (mais baixa) pertence a tarefa de menor ID, e assim por diante, conforme o
 * requisito de ordenacao descrescente por ID de baixo para cima.
 */
static void montar_linhas(const Simulador* sim, int* linha) {
    int n = sim->qtde_tarefas;
    int* ordem = (int*)malloc(n * sizeof(int));
    for (int i = 0; i < n; i++) ordem[i] = i;

    /* insertion sort por ID numerico crescente e, em empate, pelo nome. Na
       pratica o parser ja entrega ordenado, mas este passo garante a ordenacao
       independente da origem dos dados (inclusive apos edicoes no debug). */
    for (int i = 1; i < n; i++) {
        int chave = ordem[i];
        int j = i - 1;
        while (j >= 0) {
            const TaskControlBlock* a = &sim->tarefas[ordem[j]];
            const TaskControlBlock* b = &sim->tarefas[chave];
            int maior = 0;
            if (a->id != b->id) {
                maior = a->id > b->id;
            } else {
                /* mesmo que o parser: empate por nome sem diferenciar caixa */
                const char* pa = a->nome;
                const char* pb = b->nome;
                int ci = 0;
                while (*pa && *pb) {
                    int ca = toupper((unsigned char)*pa);
                    int cb = toupper((unsigned char)*pb);
                    if (ca != cb) { ci = (ca > cb) ? 1 : -1; break; }
                    pa++; pb++;
                }
                if (ci == 0 && *pa != *pb) ci = (*pa == '\0') ? -1 : 1;
                maior = ci > 0;
            }
            if (!maior) break;
            ordem[j + 1] = ordem[j];
            j--;
        }
        ordem[j + 1] = chave;
    }
    for (int k = 0; k < n; k++) linha[ordem[k]] = k;
    free(ordem);
}

/* Desenha os padroes de preenchimento (pontilhado, hachurado, etc.) no <defs>. */
static void desenhar_defs(FILE* f) {
    fprintf(f,
        "  <defs>\n"
        /* tarefa suspensa: fundo preto com pontilhado claro (requisito 2.1) */
        "    <pattern id=\"patBloqueado\" width=\"8\" height=\"8\" patternUnits=\"userSpaceOnUse\">\n"
        "      <rect width=\"8\" height=\"8\" fill=\"#000000\"/>\n"
        "      <circle cx=\"2\" cy=\"2\" r=\"1.4\" fill=\"#ffffff\"/>\n"
        "      <circle cx=\"6\" cy=\"6\" r=\"1.4\" fill=\"#ffffff\"/>\n"
        "    </pattern>\n"
        "    <pattern id=\"patDesligado\" width=\"8\" height=\"8\" patternUnits=\"userSpaceOnUse\">\n"
        "      <rect width=\"8\" height=\"8\" fill=\"#e9e9e9\"/>\n"
        "      <line x1=\"0\" y1=\"8\" x2=\"8\" y2=\"0\" stroke=\"#999999\" stroke-width=\"1.2\"/>\n"
        "    </pattern>\n"
        /* hachura usada quando um servidor esta executando (requisito 4 do B).
           Duas linhas (branca larga + preta fina) garantem contraste tanto em
           cores claras quanto escuras. */
        "    <pattern id=\"patServidor\" width=\"10\" height=\"10\" patternUnits=\"userSpaceOnUse\">\n"
        "      <rect width=\"10\" height=\"10\" fill=\"none\"/>\n"
        "      <line x1=\"0\" y1=\"10\" x2=\"10\" y2=\"0\" stroke=\"#ffffff\" stroke-width=\"2.6\" stroke-opacity=\"0.90\"/>\n"
        "      <line x1=\"3\" y1=\"10\" x2=\"13\" y2=\"0\" stroke=\"#000000\" stroke-width=\"1.2\" stroke-opacity=\"0.75\"/>\n"
        "    </pattern>\n"
        /* linhas horizontais claras sobre a cor da tarefa aperi./espor. em
           execucao; diferente do pontilhado preto/branco das tarefas
           suspensas e da hachura diagonal dos servidores */
        "    <pattern id=\"patAperiodica\" width=\"6\" height=\"6\" patternUnits=\"userSpaceOnUse\">\n"
        "      <rect width=\"6\" height=\"6\" fill=\"none\"/>\n"
        "      <line x1=\"0\" y1=\"3\" x2=\"6\" y2=\"3\" stroke=\"#ffffff\" stroke-width=\"1.2\" stroke-opacity=\"0.85\"/>\n"
        "    </pattern>\n"
        "  </defs>\n");
}

/*
 * Rotulo pequeno (ex.: "L1", "IO") usado nos eventos de sincronizacao.
 * `cheio` = fundo na cor do evento com texto branco; senao, contorno.
 */
static void desenhar_rotulo(FILE* f, double x, double y, const char* txt,
                            int cheio, const char* cor) {
    double w = 6.5 * (double)strlen(txt) + 4.0;
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"11\" rx=\"2\" fill=\"%s\" stroke=\"%s\" stroke-width=\"1\"/>\n",
        x, y, w, cheio ? cor : "#ffffff", cor);
    fprintf(f,
        "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"9\" font-weight=\"bold\" fill=\"%s\">%s</text>\n",
        x + 2, y + 9, cheio ? "#ffffff" : cor, txt);
}

/* Desenha a legenda explicando todos os elementos graficos usados no grafico. */
static void desenhar_legenda(FILE* f, double x0) {
    double x = x0;
    double y1 = 42.0;   /* linha 1 da legenda */
    double y2 = 62.0;   /* linha 2 da legenda */
    double y3 = 82.0;   /* linha 3 da legenda */
    double y4 = 102.0;  /* linha 4 da legenda */
    double y5 = 122.0;  /* linha 5 da legenda */
    double s = 12.0;    /* tamanho do quadrado de amostra */
    double ty = 0.0;    /* deslocamento do texto para alinhar com a amostra */

    /* linha 1 ------------------------------------------------------------- */
    /* execucao (cor solida da tarefa) */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"#3f51b5\" stroke=\"#000000\" stroke-width=\"1\"/>\n",
        x, y1 - s + 3, s, s);
    ty = y1 + 1;
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Executando (cor da tarefa + CPU)</text>\n", x + s + 6, ty);
    x += 230;

    /* pronta (ausencia de cor) */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"none\" stroke=\"#999999\" stroke-width=\"1\"/>\n",
        x, y1 - s + 3, s, s);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Pronta (na fila)</text>\n", x + s + 6, ty);
    
    /* linha 2 ------------------------------------------------------------- */
    x = x0;//x += 150;

    /* suspensa / bloqueada */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patBloqueado)\" stroke=\"#000000\" stroke-width=\"1\"/>\n",
        x, y2 - s + 3, s, s);
    ty = y2 + 1;
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Suspensa (bloqueada)</text>\n", x + s + 6, ty);
    x += 230;

    /* CPU desligada */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patDesligado)\" stroke=\"#666666\" stroke-width=\"1\"/>\n",
        x, y2 - s + 3, s, s);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">CPU desligada</text>\n", x + s + 6, ty);

    /* linha 3 ------------------------------------------------------------- */
    x = x0;
    /* chegada: triangulo verde apontando para baixo */
    fprintf(f,
        "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#2e7d32\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
        x + 2, y3 - s + 3, x + s + 2, y3 - s + 3, x + 7, y3 + 3);
    ty = y3 + 1;
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Chegada da tarefa</text>\n", x + s + 10, ty);
    x += 230;

    /* termino: triangulo preto apontando para cima */
    fprintf(f,
        "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#000000\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
        x + 2, y3 + 3, x + s + 2, y3 + 3, x + 7, y3 - s + 3);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Termino</text>\n", x + s + 10, ty);
    
    /* linha 4 ------------------------------------------------------------- */
    //x += 110;
    x = x0;

    /* prazo perdido: losango vermelho */
    fprintf(f,
        "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#d32f2f\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
        x + 7, y4 - s + 3, x + 7 + 5, y4 - 2, x + 7, y4 + 3, x + 7 - 5, y4 - 2);
    ty = y4 + 1;
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Prazo perdido</text>\n", x + s + 12, ty);
    x += 230;

    /* sorteio: circulo ciano */
    fprintf(f, "  <circle cx=\"%.1f\" cy=\"%.1f\" r=\"5\" fill=\"#0288d1\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
        x + 7, y4 - 2);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Sorteio (desempate)</text>\n", x + s + 12, ty);
    
    /* linha 5 ------------------------------------------------------------- */
    x = x0;

    /* desligamento de CPU: linha vermelha vertical */
    fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#d32f2f\" stroke-width=\"2\"/>\n",
        x + 7, y5 - s + 3, x + 7, y5 + 3);
    ty = y5 + 1;
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">CPU desligada (evento)</text>\n", x + s + 12, ty);
    x += 230;

    /* preempcao por quantum: barra vertical laranja */
    fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#ef6c00\" stroke-width=\"3\"/>\n",
        x + 7, y5 - s + 3, x + 7, y5 + 3);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Preempcao por quantum</text>\n", x + s + 12, ty);

    /* linha 6: elementos introduzidos no projeto B ------------------------ */
    x = x0;
    double y6 = 142.0;
    ty = y6 + 1;

    /* servidor executando: cor do servidor + hachura diagonal */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"#5c6bc0\" stroke=\"#000000\" stroke-width=\"1\"/>\n",
        x, y6 - s + 3, s, s);
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patServidor)\"/>\n",
        x, y6 - s + 3, s, s);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Servidor executando (hachura)</text>\n",
        x + s + 6, ty);
    x += 230;

    /* tarefa aperiodica/esporadica executando: cor + borda tracejada */
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"#8bc34a\" stroke=\"#000000\" stroke-width=\"1.6\" stroke-dasharray=\"4 2\"/>\n",
        x, y6 - s + 3, s, s);
    fprintf(f,
        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patAperiodica)\"/>\n",
        x, y6 - s + 3, s, s);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Aperi./espor. executando (tracejada)</text>\n",
        x + s + 6, ty);
    x += 270;

    /* reabastecimento do Sporadic Server: cruz verde */
    fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#2e7d32\" stroke-width=\"2\"/>\n",
        x + 7, y6 - 5, x + 7, y6 + 5);
    fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#2e7d32\" stroke-width=\"2\"/>\n",
        x + 2, y6, x + 12, y6);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Reabastecimento do SS</text>\n",
        x + s + 8, ty);

    /* linhas 7 e 8: eventos de sincronizacao --------------------------- */
    double y7 = 162.0, y8 = 182.0;
    x = x0;
    desenhar_rotulo(f, x, y7 - 9, "L1", 1, "#6a1b9a");
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Obteve mutex 1 (lock)</text>\n", x + 24, y7 + 1);
    x += 230;
    desenhar_rotulo(f, x, y7 - 9, "U1", 0, "#6a1b9a");
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Liberou mutex 1 (unlock)</text>\n", x + 24, y7 + 1);
    x += 270;
    desenhar_rotulo(f, x, y7 - 9, "IO", 1, "#795548");
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Inicio de E/S</text>\n", x + 24, y7 + 1);

    x = x0;
    desenhar_rotulo(f, x, y8 - 9, "S0", 1, "#00796b");
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Enviou msg (canal 0)</text>\n", x + 24, y8 + 1);
    x += 230;
    desenhar_rotulo(f, x, y8 - 9, "R0", 0, "#00796b");
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Recebeu msg (canal 0)</text>\n", x + 24, y8 + 1);
    x += 270;
    fprintf(f, "  <rect x=\"%.1f\" y=\"%.1f\" width=\"8\" height=\"8\" fill=\"#000000\"/>\n", x + 2, y8 - 7);
    fprintf(f, "  <rect x=\"%.1f\" y=\"%.1f\" width=\"8\" height=\"8\" fill=\"#ffffff\" stroke=\"#000000\" stroke-width=\"1.2\"/>\n", x + 14, y8 - 7);
    fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"12\">Suspensao / retorno a fila</text>\n", x + 30, y8 + 1);
}

/*
 * Desenha os marcadores de eventos (chegada, termino, prazo perdido e sorteio)
 * sobre a linha da tarefa correspondente e o marcador de desligamento sobre a
 * faixa da CPU.
 *
 * Observacao: o campo `id_tarefa` dos eventos registrados pelo simulador guarda
 * o INDICE do vetor de tarefas (e nao o id da tarefa), por isso ele e usado
 * diretamente como indice em sim->tarefas.
 */
static void desenhar_eventos(FILE* f, const Simulador* sim, const int* linha,
                             double x0, double cw, double task_top,
                             double row_h, double cpu_top, double cpu_h) {
    int nt = sim->qtde_tarefas;
    for (int e = 0; e < sim->qtde_eventos; e++) {
        EventoGantt ev = sim->eventos[e];

        if (ev.tipo == EVT_DESLIGA) {
            double cx = x_evento(ev.tick, ev.tipo, x0, cw);
            double cy = cpu_top + ev.cpu * cpu_h;
            fprintf(f,
                "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#d32f2f\" stroke-width=\"2\"/>\n",
                cx, cy, cx, cy + cpu_h);
            continue;
        }
        if (ev.id_tarefa < 0 || ev.id_tarefa >= nt) continue;

        int k = linha[ev.id_tarefa];
        double y = task_top + (nt - 1 - k) * row_h;

        /* Reabastecimento do Sporadic Server: cruz verde na linha do servidor. */
        if (ev.tipo == EVT_REABASTECIMENTO) {
            double cx = x_evento(ev.tick, ev.tipo, x0, cw);
            double yc = y + row_h / 2.0;
            fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#2e7d32\" stroke-width=\"2\"/>\n",
                cx - 5, yc, cx + 5, yc);
            fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#2e7d32\" stroke-width=\"2\"/>\n",
                cx, yc - 5, cx, yc + 5);
            continue;
        }

        double ytop = y;
        double ybot = y + row_h;
        double yc = y + row_h / 2.0;
        double cx = x_evento(ev.tick, ev.tipo, x0, cw);

        switch (ev.tipo) {
            case EVT_CHEGADA: /* triangulo verde para baixo (chegada) */
                fprintf(f,
                    "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#2e7d32\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
                    cx - 5, ytop, cx + 5, ytop, cx, ytop + 9);
                break;
            case EVT_FIM: /* triangulo preto para cima (termino) */
                fprintf(f,
                    "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#000000\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
                    cx - 5, ybot, cx + 5, ybot, cx, ybot - 9);
                break;
            case EVT_DEADLINE: /* losango vermelho (prazo perdido) */
                fprintf(f,
                    "  <polygon points=\"%.1f,%.1f %.1f,%.1f %.1f,%.1f %.1f,%.1f\" fill=\"#d32f2f\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
                    cx, yc - 6, cx + 6, yc, cx, yc + 6, cx - 6, yc);
                break;
            case EVT_SORTEIO: /* circulo ciano (sorteio) */
                fprintf(f,
                    "  <circle cx=\"%.1f\" cy=\"%.1f\" r=\"4\" fill=\"#0288d1\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
                    cx, yc);
                break;
            case EVT_QUANTUM: /* barra vertical laranja (preempcao por quantum) */
                fprintf(f,
                    "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#ef6c00\" stroke-width=\"3\"/>\n",
                    cx, ytop, cx, ybot);
                break;
            /*
             * Eventos de sincronizacao: rotulos com o id do recurso. Mutex no
             * topo da linha, E/S no meio e mensagens embaixo, para reduzir
             * sobreposicao quando varios ocorrem no mesmo instante.
             */
            case EVT_MUTEX_LOCK:
            case EVT_MUTEX_UNLOCK: {
                char txt[16];
                snprintf(txt, sizeof(txt), "%c%d",
                         ev.tipo == EVT_MUTEX_LOCK ? 'L' : 'U', ev.recurso);
                desenhar_rotulo(f, cx + 1, ytop + 1, txt,
                                ev.tipo == EVT_MUTEX_LOCK, "#6a1b9a");
                break;
            }
            case EVT_IO:
                desenhar_rotulo(f, cx + 1, yc - 5.5, "IO", 1, "#795548");
                break;
            case EVT_ENVIO:
            case EVT_RECEBIMENTO: {
                char txt[16];
                snprintf(txt, sizeof(txt), "%c%d",
                         ev.tipo == EVT_ENVIO ? 'S' : 'R', ev.recurso);
                desenhar_rotulo(f, cx + 1, ybot - 12, txt,
                                ev.tipo == EVT_ENVIO, "#00796b");
                break;
            }
            case EVT_BLOQUEIO: /* quadrado preto: tarefa suspensa */
                fprintf(f,
                    "  <rect x=\"%.1f\" y=\"%.1f\" width=\"8\" height=\"8\" fill=\"#000000\" stroke=\"#ffffff\" stroke-width=\"1\"/>\n",
                    cx - 9, yc - 4);
                break;
            case EVT_DESBLOQUEIO: /* quadrado branco: voltou para a fila */
                fprintf(f,
                    "  <rect x=\"%.1f\" y=\"%.1f\" width=\"8\" height=\"8\" fill=\"#ffffff\" stroke=\"#000000\" stroke-width=\"1.2\"/>\n",
                    cx - 9, yc - 4);
                break;
            default:
                break;
        }
    }
}

int gantt_exportar_svg(const Simulador* sim, const char* caminho) {
    if (!sim || !caminho) return 1;

    FILE* f = fopen(caminho, "w");
    if (!f) return 1;

    int nt = sim->qtde_tarefas;
    int ncpu = sim->cfg->geral.qtde_cpus;
    int max_tick = sim->tick;
    if (max_tick < 0) max_tick = 0;
    int nsnap = sim->qtde_historico;
    if (nsnap > max_tick) nsnap = max_tick; /* seguranca: nao ler alem do tick */

    double cw = largura_tick(max_tick);

    /* mapeia indice do vetor de tarefas -> linha no grafico */
    int* linha = (int*)malloc(nt * sizeof(int));
    if (!linha) { fclose(f); return 1; }
    montar_linhas(sim, linha);

    /* geometria do desenho */
    /* margem esquerda dimensionada pelo maior ID, para nao cortar rotulos */
    int max_nome = 3;
    for (int i = 0; i < nt; i++) {
        int len = (int)strlen(sim->tarefas[i].nome);
        if (len > max_nome) max_nome = len;
    }
    double x0 = 30.0 + max_nome * 7.0;  /* rotulos do eixo Y */
    if (x0 < 100.0) x0 = 100.0;
    double pad_dir = 20.0;
    double chart_w = max_tick * cw;
    double row_h = 26.0;               /* altura de uma linha de tarefa */
    double cpu_h = 14.0;               /* altura de uma linha de CPU */
    double cpu_top = 205.0;            /* topo da faixa de CPUs (apos a legenda) */
    double task_gap = 10.0;
    double task_top = cpu_top + ncpu * cpu_h + task_gap;
    double task_bottom = task_top + nt * row_h;
    double axis_y = task_bottom + 12.0;
    double svg_h = axis_y + 150.0;

    double chart_fim = x0 + chart_w + pad_dir;
    double svg_w = chart_fim > 840.0 ? chart_fim : 840.0;
    if (svg_w < x0 + 780.0) svg_w = x0 + 780.0; /* espaco para a legenda */

    /* cabecalho do SVG */
    fprintf(f,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.1f\" height=\"%.1f\" viewBox=\"0 0 %.1f %.1f\" font-family=\"Arial, Helvetica, sans-serif\">\n",
        svg_w, svg_h, svg_w, svg_h);

    desenhar_defs(f);

    /* fundo */
    fprintf(f, "  <rect x=\"0\" y=\"0\" width=\"%.1f\" height=\"%.1f\" fill=\"#ffffff\"/>\n", svg_w, svg_h);

    /* titulo */
    fprintf(f,
        "  <text x=\"%.1f\" y=\"22\" font-size=\"16\" font-weight=\"bold\">"
        "Diagrama de Gantt - %s | quantum=%d | CPUs=%d | ticks=%d</text>\n",
        x0, sim->operacoes.nome, sim->cfg->geral.quantum, ncpu, max_tick);

    desenhar_legenda(f, x0);

    /* linhas de grade verticais (a cada `passo` ticks) */
    int passo = 1;
    if (max_tick > 20)   passo = 5;
    if (max_tick > 100)  passo = 10;
    if (max_tick > 500)  passo = 50;
    if (max_tick > 5000) passo = 500;
    if (max_tick > 50000) passo = 5000;

    for (int t = 0; t <= max_tick; t += passo) {
        double gx = x_tick(t, x0, cw);
        fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#eeeeee\" stroke-width=\"1\"/>\n",
            gx, cpu_top, gx, task_bottom);
    }

    /*
     * Faixa das CPUs. Alem de mostrar quando a CPU esteve desligada, a faixa
     * recebe a cor da tarefa que estava executando naquele tick. Assim a
     * atribuicao processador <-> tarefa fica explicita mesmo em segmentos de
     * apenas 1 tick (nos quais o rotulo "CPU" nao caberia na linha da tarefa).
     */
    char css[8];
    for (int c = 0; c < ncpu; c++) {
        double y = cpu_top + c * cpu_h;
        fprintf(f, "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"#ffffff\" stroke=\"#cccccc\" stroke-width=\"1\"/>\n",
            x0, y, chart_w, cpu_h);

        if (max_tick > 0) {
            int h = 0;
            while (h < nsnap) {
                int desl;
                int task = cpu_na_fatia(sim->historico[h], c, &desl);
                int fim = h + 1;

                while (fim < nsnap) {
                    int d2;
                    int t2 = cpu_na_fatia(sim->historico[fim], c, &d2);
                    if (d2 != desl) break;
                    if (!desl && t2 != task) break;
                    fim++;
                }

                double rx = x_tick(h, x0, cw);
                double rw = (fim - h) * cw;

                if (desl == 1) {
                    fprintf(f,
                        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patDesligado)\"/>\n",
                        rx, y, rw, cpu_h);
                } else if (task >= 0 && task < sim->historico[h]->qtde_tarefas) {
                    cor_css(sim->historico[h]->snapshots[task].tcb.cor, css);
                    fprintf(f,
                        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"%s\" fill-opacity=\"0.90\"/>\n",
                        rx, y, rw, cpu_h, css);
                }
                h = fim;
            }
        }
        fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"11\" text-anchor=\"end\">CPU%d</text>\n",
            x0 - 6, y + cpu_h * 0.75, c);
    }

    /* linhas das tarefas */

    for (int i = 0; i < nt; i++) {
        int k = linha[i];
        double y = task_top + (nt - 1 - k) * row_h;

        /* fundo da linha */
        fprintf(f, "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"#ffffff\" stroke=\"#dddddd\" stroke-width=\"1\"/>\n",
            x0, y, chart_w, row_h);

        if (max_tick > 0) {
            int h = 0;
            while (h < nsnap) {
                /* tarefas incluidas no debug nao existem em fatias antigas */
                if (i >= sim->historico[h]->qtde_tarefas) { h++; continue; }
                EstadoTarefa est = sim->historico[h]->snapshots[i].tcb.estado;
                int cpu = sim->historico[h]->snapshots[i].tcb.cpu;
                int fim = h + 1;
                while (fim < nsnap &&
                       i < sim->historico[fim]->qtde_tarefas &&
                       sim->historico[fim]->snapshots[i].tcb.estado == est &&
                       sim->historico[fim]->snapshots[i].tcb.cpu == cpu)
                    fim++;

                double rx = x_tick(h, x0, cw);
                double rw = (fim - h) * cw;

                if (est == TASK_EXECUTANDO) {
                    /*
                     * A cor usada e a do snapshot (permite que o usuario altere
                     * a cor no meio da simulacao no modo debug). O estado
                     * guarda tambem o tipo/servidor da entidade.
                     */
                    const TaskControlBlock* tb = &sim->historico[h]->snapshots[i].tcb;
                    cor_css(tb->cor, css);

                    if (tb->servidor != SERV_NENHUM) {
                        /* Servidor executando: cor do servidor + hachura. */
                        fprintf(f,
                            "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"%s\" stroke=\"#000000\" stroke-width=\"1.2\"/>\n",
                            rx, y, rw, row_h, css);
                        fprintf(f,
                            "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patServidor)\"/>\n",
                            rx, y, rw, row_h);
                        if (rw >= cw * 1.5) {
                            fprintf(f,
                                "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"10\" text-anchor=\"middle\" fill=\"%s\">CPU%d</text>\n",
                                rx + rw / 2.0, y + row_h * 0.62, cor_texto(tb->cor), cpu);
                        }
                    } else if (tb->tipo == TIPO_APERIODICA ||
                               tb->tipo == TIPO_ESPORADICA) {
                        /*
                         * Carga aperi./espor. executando: cor propria, borda
                         * tracejada e pontilhado (requisito 4 do projeto B).
                         */
                        fprintf(f,
                            "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"%s\" stroke=\"#000000\" stroke-width=\"1.6\" stroke-dasharray=\"4 2\"/>\n",
                            rx, y, rw, row_h, css);
                        fprintf(f,
                            "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patAperiodica)\"/>\n",
                            rx, y, rw, row_h);
                        if (rw >= cw * 1.5) {
                            fprintf(f,
                                "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"10\" text-anchor=\"middle\" fill=\"%s\">CPU%d</text>\n",
                                rx + rw / 2.0, y + row_h * 0.62, cor_texto(tb->cor), cpu);
                        }
                    } else {
                        /* Tarefa periodica: preenchimento solido. */
                        fprintf(f,
                            "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"%s\" stroke=\"#000000\" stroke-width=\"0.5\"/>\n",
                            rx, y, rw, row_h, css);
                        if (rw >= cw * 1.5) {
                            fprintf(f,
                                "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"10\" text-anchor=\"middle\" fill=\"%s\">CPU%d</text>\n",
                                rx + rw / 2.0, y + row_h * 0.62, cor_texto(tb->cor), cpu);
                        }
                    }
                } else if (est == TASK_PRONTO) {
                    fprintf(f,
                        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"none\" stroke=\"#999999\" stroke-width=\"1\"/>\n",
                        rx, y, rw, row_h);
                } else if (est == TASK_BLOQUEADO) {
                    fprintf(f,
                        "  <rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"url(#patBloqueado)\" stroke=\"#000000\" stroke-width=\"1\"/>\n",
                        rx, y, rw, row_h);
                }
                /* estados INATIVO/FINALIZADO sao deixados em branco */

                h = fim;
            }
        }

        fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"11\" text-anchor=\"end\">",
            x0 - 6, y + row_h * 0.65);
        escrever_texto_xml(f, sim->tarefas[i].nome);
        fprintf(f, "</text>\n");
    }

    /* eixo X e rotulos dos ticks */
    fprintf(f, "  <line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#000000\" stroke-width=\"1\"/>\n",
        x0, axis_y, x0 + chart_w, axis_y);
    for (int t = 0; t <= max_tick; t += passo) {
        double gx = x_tick(t, x0, cw);
        fprintf(f, "  <text x=\"%.1f\" y=\"%.1f\" font-size=\"10\" text-anchor=\"middle\">%d</text>\n",
            gx, axis_y + 14, t);
    }

    /* eventos por cima de tudo */
    desenhar_eventos(f, sim, linha, x0, cw, task_top, row_h, cpu_top, cpu_h);

    fprintf(f, "</svg>\n");
    fclose(f);
    free(linha);
    return 0;
}
/* Nome curto de um evento para a listagem textual. */
static const char* nome_evento(TipoEvento t) {
    switch (t) {
        case EVT_CHEGADA:         return "chegada";
        case EVT_FIM:             return "termino";
        case EVT_DEADLINE:        return "PRAZO PERDIDO";
        case EVT_SORTEIO:         return "sorteio";
        case EVT_DESLIGA:         return "CPU desligada";
        case EVT_QUANTUM:         return "fim do quantum";
        case EVT_REABASTECIMENTO: return "reabastecimento SS";
        case EVT_MUTEX_LOCK:      return "lock mutex";
        case EVT_MUTEX_UNLOCK:    return "unlock mutex";
        case EVT_IO:              return "inicio E/S";
        case EVT_ENVIO:           return "envio canal";
        case EVT_RECEBIMENTO:     return "recebimento canal";
        case EVT_BLOQUEIO:        return "suspensa";
        case EVT_DESBLOQUEIO:     return "pronta novamente";
    }
    return "?";
}

/*
 * Gantt textual: uma coluna por tick e uma linha por CPU/tarefa (ID menor
 * mais perto do eixo X, como no SVG). Simbolos: digito = executando nessa
 * CPU, '.' = pronta, '#' = suspensa, 'x' = CPU desligada, '=' = CPU ocupada.
 */
void gantt_imprimir_console(const Simulador* sim, FILE* out, int janela) {
    int nt = sim->qtde_tarefas;
    int fim = sim->qtde_historico;
    if (fim > sim->tick) fim = sim->tick;
    int ini = (janela > 0 && fim > janela) ? fim - janela : 0;

    int larg = 6;
    for (int i = 0; i < nt; i++) {
        int len = (int)strlen(sim->tarefas[i].nome);
        if (len > larg) larg = len;
    }

    fprintf(out, "\n--- Gantt (ticks %d..%d) ---  digito=executando na CPU  "
                 ".=pronta  #=suspensa  x=CPU desligada  ==CPU ocupada\n",
            ini, fim > 0 ? fim - 1 : 0);

    for (int c = 0; c < sim->cfg->geral.qtde_cpus; c++) {
        fprintf(out, "%*s%d |", larg - 1, "CPU", c);
        for (int h = ini; h < fim; h++) {
            int desl;
            int task = cpu_na_fatia(sim->historico[h], c, &desl);
            fputc(desl == 1 ? 'x' : (task >= 0 ? '=' : ' '), out);
        }
        fputs("|\n", out);
    }

    int* linha = (int*)malloc((nt > 0 ? nt : 1) * sizeof(int));
    int* ordem = (int*)malloc((nt > 0 ? nt : 1) * sizeof(int));
    if (!linha || !ordem) { free(linha); free(ordem); return; }
    montar_linhas(sim, linha);
    for (int i = 0; i < nt; i++) ordem[linha[i]] = i;

    for (int k = nt - 1; k >= 0; k--) {
        int i = ordem[k];
        fprintf(out, "%*s |", larg, sim->tarefas[i].nome);
        for (int h = ini; h < fim; h++) {
            const SnapshotSistema* s = sim->historico[h];
            char ch = ' ';
            if (i < s->qtde_tarefas) {
                const TaskControlBlock* t = &s->snapshots[i].tcb;
                if (t->estado == TASK_EXECUTANDO)
                    ch = (t->cpu >= 0 && t->cpu < 10) ? (char)('0' + t->cpu) : '*';
                else if (t->estado == TASK_PRONTO) ch = '.';
                else if (t->estado == TASK_BLOQUEADO) ch = '#';
            }
            fputc(ch, out);
        }
        fputs("|\n", out);
    }
    free(linha);
    free(ordem);

    /* eixo: marca a cada 10 ticks */
    fprintf(out, "%*s  ", larg, "");
    for (int h = ini; h < fim; h++) fputc(h % 10 == 0 ? '|' : (h % 5 == 0 ? '+' : '-'), out);
    fputc('\n', out);
    fprintf(out, "%*s  ", larg, "t");
    for (int h = ini; h < fim; ) {
        if (h % 10 == 0) {
            char num[16];
            int n = snprintf(num, sizeof(num), "%d", h);
            fputs(num, out);
            h += n;
        } else {
            fputc(' ', out);
            h++;
        }
    }
    fputc('\n', out);

    /* eventos do ultimo tick executado e do inicio do tick atual */
    int algum = 0;
    for (int e = 0; e < sim->qtde_eventos; e++) {
        const EventoGantt* ev = &sim->eventos[e];
        if (ev->tick < sim->tick - 1) continue;
        if (!algum) fprintf(out, "Eventos recentes:");
        algum = 1;
        fprintf(out, " [t=%d %s", ev->tick, nome_evento(ev->tipo));
        if (ev->recurso >= 0) fprintf(out, " %d", ev->recurso);
        if (ev->id_tarefa >= 0 && ev->id_tarefa < nt)
            fprintf(out, " %s", sim->tarefas[ev->id_tarefa].nome);
        if (ev->cpu >= 0) fprintf(out, " CPU%d", ev->cpu);
        fputc(']', out);
    }
    if (algum) fputc('\n', out);
}
