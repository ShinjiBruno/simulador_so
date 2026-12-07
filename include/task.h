#ifndef TASK_H
#define TASK_H

/*
 *   - tarefas aperiodicas : periodo == 0. Sao ativadas uma unica vez, no
 *                           instante de ingresso, e nao possuem restricao de
 *                           intervalo minimo entre ativacoes;
 *   - tarefas esporadicas : periodo < 0. O valor absoluto do periodo e o
 *                           intervalo minimo entre duas ativacoes
 *                           consecutivas. As ativacoes sao informadas em
 *                           `lista_eventos` (tempos relativos ao ingresso);
 *   - servidores           : tarefas periodicas cujo ID comeca por BS, PS,
 *                           DS ou SS (Background, Polling, Deferrable e
 *                           Sporadic Server). O servidor nao executa codigo
 *                           proprio: ele empresta a sua prioridade/capacidade
 *                           para atender a fila global de tarefas
 *                           aperiodicas/esporadicas.
 *
 * Toda a informacao de uma tarefa/servidor (antes, durante e depois da
 * simulacao) fica armazenada nesta unica estrutura (TCB), inclusive o estado
 * de execucao e os dados internos dos servidores.
 * ---------------------------------------------------------------------------
 */

/*
 * Limites usados pelos vetores internos dos servidores. Os tamanhos sao
 * pequenos de proposito: o TCB e copiado em todos os snapshots do historico
 * (modo passo-a-passo), portanto manter o TCB compacto reduz o consumo de
 * memoria. Caso esses limites sejam atingidos, o simulador avisa no console e
 * continua a execucao sem corromper o estado: a ocorrencia esporadica
 * excedente e descartada e, no SS, a capacidade e somada ao reabastecimento
 * mais antigo.
 */
#define MAX_REABASTECIMENTOS  8
#define MAX_ATIV_PENDENTES    8
#define TAM_MOTIVO           128
#define TAM_NOME             24

typedef enum {
    TASK_INATIVO    = 0, //ainda nao criada ou entre ativacoes periodicas
    TASK_PRONTO     = 1, //ativada e na fila de prontos, aguardando CPU
    TASK_EXECUTANDO = 2, // ocupando uma CPU
    TASK_BLOQUEADO  = 3, // suspensa (evento, I/O, mutex, etc)
    TASK_FINALIZADO = 4  // concluiu todas as suas execucoes
} EstadoTarefa;

// Tipo de carga da tarefa (independe de ela ser ou nao um servidor).
typedef enum {
    TIPO_PERIODICA  = 0,
    TIPO_APERIODICA = 1,
    TIPO_ESPORADICA = 2
} TipoTarefa;

/*
 * acoes de sincronizacao/bloqueio informadas em `lista_eventos` das tarefas
 * periodicas e aperiodicas (objetivos 2 e 3; requisitos 3.1 e 3.3.5 do
 * projeto A). O instante de cada acao e relativo ao tempo de CPU ja
 * executado na ativacao corrente (campo `corrido`), pois e a execucao da
 * tarefa que "chega" ao ponto do codigo que pede o mutex, faz E/S etc.
 */
typedef enum {
    ACAO_LOCK   = 0, // Lm@t   : solicita o mutex m
    ACAO_UNLOCK = 1, // Um@t   : libera o mutex m
    ACAO_IO     = 2, // IO@t:d : operacao de E/S que suspende a tarefa por d ticks
    ACAO_ENVIA  = 3, // Sc@t   : envia uma mensagem pelo canal c
    ACAO_RECEBE = 4  // Rc@t   : recebe uma mensagem do canal c (bloqueia se vazio)
} TipoAcao;

typedef struct {
    TipoAcao tipo;
    int      recurso;  // mutex ou canal (-1 para E/S)
    int      instante; // tempo de CPU da ativacao em que a acao ocorre
    int      duracao;  // duracao da E/S (somente ACAO_IO)
} AcaoTarefa;

// Motivo pelo qual uma tarefa esta em TASK_BLOQUEADO.
typedef enum {
    BLOQ_NENHUM = 0,
    BLOQ_MANUAL = 1, // bloqueada pelo usuario no modo debug
    BLOQ_MUTEX  = 2, // aguardando mutex ocupado
    BLOQ_IO     = 3, // aguardando o fim de uma E/S
    BLOQ_RECEBE = 4  // aguardando mensagem em um canal vazio
} MotivoBloqueio;

// Quantidade de mutexes/canais distintos (ids 0..MAX_RECURSOS-1).
#define MAX_RECURSOS 64

// Valor de `ultimo_tick_exec` para quem nunca executou.
#define TICK_NUNCA (-2)

// Tipo de servidor. SERV_NENHUM indica uma tarefa comum.
typedef enum {
    SERV_NENHUM    = 0,
    SERV_BACKGROUND = 1, // BSxx
    SERV_POLLING    = 2, // PSxx
    SERV_DEFERRABLE = 3, // DSxx
    SERV_ESPORADICO = 4  // SSxx
} TipoServidor;

typedef struct {
    //parametros de configuracao
    char    nome[TAM_NOME]; // ID original do arquivo (ex.: "t01", "SS1", "15")
    int     id;             // parte numerica do ID (chave de ordenacao)
    char    cor[7];         //hexadecimal  + '\0' */
    int     ingresso;
    int     duracao;        // C da tarefa (ou capacidade C do servidor)
    int     periodo;        // >0 periodica/servidor; 0 aperiodica; <0 esporadica
    int     prazo;          // deadline relativo (0 = sem deadline)

    // Classificacao da tarefa
    TipoTarefa   tipo;
    TipoServidor servidor;

    // ----- tarefas esporadicas -------------------------------------------
    int     min_intervalo;      // abs(periodo): intervalo minimo entre ativacoes
    int    *ocorrencias;        // instantes relativos ao ingresso
    int     qtde_ocorrencias;   // tamanho da lista de ocorrencias
    int     ocorrencias_processadas; // quantas ocorrencias ja chegaram
    // Ativacoes que chegaram enquanto uma ocorrencia anterior ainda estava
    // ativa (so ocorre quando deadline > intervalo minimo).
    int     ativ_pendentes[MAX_ATIV_PENDENTES];
    int     qtde_ativ_pendentes;

    //parametros de simulacao
    EstadoTarefa estado;
    int     cpu;          // indice da CPU ocupada (-1 se nenhuma)
    int     execucoes;    // quantas ativacoes ja concluiram
    int     ativacoes;    // quantas ativacoes ja ocorreram
    int     proxima_ativ; // proximo instante de ativacao periodica
    int     restante;     // tempo de execucao restante da ativacao atual
    int     deadline_abs; // deadline absoluto da ativacao corrente (-1 = nenhum)
    int     ativacao_abs; // instante absoluto da ativacao corrente
    int     corrido;      // tempo ja executado na ativacao corrente
    int     perdeu_prazo; // 1 se a ativacao corrente ja perdeu o prazo
    int     quantum_cont; // ticks ja consumidos na fatia de tempo atual
    int     tempo_fila;   // instante em que entrou (por ultimo) na fila de prontos

    // Resultado do teste de escalabilidade (requisito 3 do projeto B).
    int     rejeitada;            // 1 = nao aceita para execucao
    char    motivo_rejeicao[TAM_MOTIVO];

    // ----- estado interno dos servidores --------------------------------
    int     capacidade;      // capacidade restante em ticks (servidor)
    int     capacidade_max;  // capacidade total por periodo (C do servidor)
    int     server_ativo;    // 1 = servidor "armado" no periodo corrente
    int     atendendo;       // indice da tarefa aperi./espor. em atendimento (-1)
    int     servidor_dono;   // (na tarefa atendida) indice do servidor (-1)

    // Servidor esporadico (SS): controle dos intervalos ativos e do
    // reabastecimento da capacidade.
    int     ss_em_burst;          // 1 = dentro de um intervalo ativo
    int     ss_burst_inicio;      // inicio do intervalo ativo corrente
    int     ss_burst_consumido;   // capacidade consumida no intervalo corrente
    int     ss_rep_tick[MAX_REABASTECIMENTOS]; // instantes de reabastecimento
    int     ss_rep_qtd[MAX_REABASTECIMENTOS];  // quantidade a reabastecer
    int     qtde_ss_rep;

    // ----- eventos de sincronizacao (lista_eventos) ---------------------
    // O vetor de acoes nao muda durante a simulacao (os snapshots apenas
    // compartilham o ponteiro), igual a lista de ocorrencias.
    AcaoTarefa    *acoes;         // ordenadas por instante
    int            qtde_acoes;
    int            prox_acao;     // proxima acao da ativacao corrente
    MotivoBloqueio bloq_motivo;   // por que esta em TASK_BLOQUEADO
    int            bloq_recurso;  // mutex/canal aguardado (-1)
    int            bloq_ate;      // tick em que a E/S termina
    int            bloq_desde;    // tick em que bloqueou (ordem FIFO de espera)

    // ----- apoio ao escalonador ------------------------------------------
    // Ultimo tick em que a entidade executou: usado no criterio (1) de
    // desempate (quem executava imediatamente antes do escalonamento).
    int     ultimo_tick_exec;
    // CPU em que o quantum expirou no tick anterior (-1 = nao expirou). O
    // evento EVT_QUANTUM so e registrado se a entidade realmente perder a
    // CPU; se ela continuar sozinha na mesma CPU nao houve preempcao.
    int     quantum_expirou_cpu;

} TaskControlBlock;

#endif
