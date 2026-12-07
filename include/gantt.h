#ifndef GANTT_H
#define GANTT_H

#include <stdio.h>
#include "simulador.h"

/*
 * Gera o diagrama de Gantt da simulacao em um arquivo de imagem.
 *
 * O diagrama e produzido no formato SVG (imagem vetorial), o que permite
 * visualizar toda a simulacao sem se limitar a um tempo maximo: as dimensoes
 * do arquivo sao calculadas dinamicamente a partir do numero de ticks.
 *
 * Parametros:
 *   sim    - simulador cujo historico (snapshots e eventos) sera desenhado;
 *   caminho- caminho do arquivo de saida (ex.: "gantt.svg").
 *
 * Retorno:
 *   0 em caso de sucesso; valor diferente de zero em caso de erro.
 */
int gantt_exportar_svg(const Simulador* sim, const char* caminho);

/*
 * Mostra na tela um Gantt textual com o estado atual do historico (usado a
 * cada passo do modo debug, requisito 2.3 do projeto A). Para caber no
 * terminal, exibe apenas os ultimos `janela` ticks (o SVG contem tudo).
 */
void gantt_imprimir_console(const Simulador* sim, FILE* out, int janela);

#endif