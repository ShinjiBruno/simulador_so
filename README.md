## Simulação de um Sistema Operacional Multitarefa de Tempo Compartilhado
## Requisitos Gerais
1. O projeto deve implementar um software que simula a execução das tarefas em um sistema operacional multitarefa preemptivo de tempo compartilhado;
2. O computador possui mais de um processador capaz de executar as tarefas do sistema. A quantidade de processadores é configurada pelo usuário, sendo, no mínimo 01 (um) e no máximo N processadores.
3. O software deve permitir a visualização gráfica da execução das tarefas dentro do sistema operacional ao longo do tempo para cada processador. Todos os eventos importantes/relevantes que acontecem ao longo da execução das tarefas devem aparecer claramente na visualização gráfica na forma de um elemento gráfico distinto para cada tipo de evento. Uma legenda destes elementos gráficos deve ser mostrada na visualização. A visualização deve indicar, claramente, em qual processador cada tarefa está executando.
4. O software deve ser configurável e permitir que o usuário controle a simulação do sistema, bem como as características do sistema que está sendo simulado. Deve ser possível avançar e retroceder a simulação, sendo que o estado atual de cada tarefa em execução pode ser modificado manualmente em qualquer passo/estágio da simulação.
5. A linguagem a ser utilizada para implementação do projeto é de livre escolha, no entanto, é necessário que o software criado possa ser executado sem a necessidade de instalar nenhuma biblioteca extra, ou qualquer outro software/runtime, ou equivalente.
6. Todo o código fonte deve ser comentado de forma que qualquer outra pessoa consiga compreender o que cada parte/função/componente de código faz e as razões/justificativas de todas as decisões/escolhas de implementação;

## Implementação Inicial do Simulador
## Requisitos:
1. O projeto deve implementar um software que simula a execução de tarefas em um sistema operacional multitarefa preemptivo de tempo compartilhado.
	1. O sistema simulado deve incluir um relógio global do sistema, sendo que a passagem do tempo deve ser simulada na forma de ticks de relógio. A simulação deve verificar se existe a necessidade de realizar alguma ação ou evento (ou algo relevante para a simulação) a cada tick do relógio. A passagem do tempo na simulação não precisa estar atrelada ao tempo no mundo real, ou seja, o tempo de simulação pode ser incrementado/decrementado sem esperar a mesma quantidade de tempo passar no mundo real.
	2. O sistema possui múltiplos processadores/CPUs/cores para executar as tarefas. O escalonador deve minimizar a ociosidade destes processadores, ou seja, não devem existir tarefas na fila de prontos e CPUs sem uso. A fila de prontos é global do sistema, ou seja, não é individual para cada CPU. Caso não seja possível atribuir uma tarefa para executar em um processador, o processador deve ser desligado. A informação sobre o período de tempo que um processador está desligamento deve ser apresentada para o usuário e também na visualização gráfica da execução das tarefas.
	3. As informações de cada tarefa (antes, durante, depois da simulação) devem ser armazenadas durante a simulação em uma única estrutura de dados, p.ex., Task Control Block (TCB);
	4. A simulação da execução das tarefas deve seguir as características de tempo informadas para cada tarefa, p.ex., instante de ingresso, duração, instante da ocorrência de eventos, etc.
	5. Dois modos de execução da simulação devem ser implementados: (a) execução passo-a-passo; (b) execução completa sem intervenção humana.
		1. No caso execução passo-a-passo (opção a), deve ser possível examinar o estado atual e as informações correntes do sistema e também de cada tarefa individualmente. A ideia é que esse modo de execução forneça um debugger do sistema.
		2. No caso execução passo-a-passo (opção a), o simulador deve permitir que o usuário avance e retroceda a simulação conforme seu desejo. Dessa forma, o histórico do estado do sistema, a cada passo da execução da simulação, deve ser armazenado na memória e deve ser usado no processo de retroceder/avançar a simulação. Retroceder/avançar a simulação tem impacto no relógio global do sistema. Além disso, simulador deve permitir que o usuário modifique o estado atual ou as características de qualquer tarefa do sistema em qualquer passo/estágio da simulação.
		3. No caso execução completa (opção b), o software mostra apenas o resultado final da simulação do sistema. Não é necessário mostrar os passos intermediários da simulação.

2. O software deve permitir a visualização gráfica da execução das tarefas dentro do sistema operacional ao longo do tempo.
	1. Apresentar um gráfico de gantt que mostra as tarefas sendo executadas ao longo do tempo e o processador usado em cada período de execução. Quando uma tarefa está executando, tal informação deve ser indicada com uma cor (definida em um parâmetro de entrada) e cada tarefa deve ter uma cor diferente. Quando uma tarefa está na fila de prontas e ela não está sendo executada, tal informação deve ser indicada como a ausência da cor. Quando uma tarefa está suspensa, por qualquer motivo, tal informação deve ser indicada com a cor preta e preenchimento diferente daquele usado para indicar a execução da tarefa (p.ex. preenchimento com pontos ao invés de sólido).
	2. Quando uma tarefa nova chega no sistema isso deve ser claramente mostrado no gráfico de gantt. Da mesma forma, quando a tarefa termina a sua execução, isso deve ser claramente mostrado no gráfico de gantt. Para isso utilize ícones, figuras, setas ou outro elemento gráfico que indique esses eventos. Esses eventos devem ser mostrados no momento exato em que eles acontecem.
	3. A atualização do gráfico de gantt deve ser compatível com o modo de execução da simulação (conforme requisito 1.4). Na execução passo a passo, o gráfico de gantt atualizado deve ser mostrado na tela para o usuário a cada passo da simulação.
	4. Ao final da simulação, o software deve gerar um arquivo do tipo imagem (p.ex. JPG, PNG, SVG, etc) contendo o gráfico de gantt correspondendo a situação final do sistema após a execução de todas as tarefas. A figura gerada não pode ser um print da janela que mostra a simulação, deve conter a imagem que representa toda a simulação e não deve estar limitada a nenhum tempo máximo de simulação.
	5. A visualização do gráfico de gantt deve ser similar as figuras da seção 6.4 do livro do Prof. Maziero. A ordem em que as tarefas aparecem no eixo Y deve ser decrescente em relação ao ID, ou seja, a tarefa com ID menor é a mais próximas do eixo X, a tarefa com o segundo ID menor aparece em cima da primeira, e assim por diante.

3. O software deve ser configurável e permitir que o usuário controle a simulação do sistema, bem como as características do sistema que está sendo simulado.
	1. O simulador deve permitir que o usuário modifique o estado atual de qualquer tarefa do sistema em qualquer passo/estágio da simulação. Caso a modificação solicitada seja semanticamente inválida ou não seja possível de ser aplicada, isso deve ser indicado claramente para o usuário.
	2. O software deve permitir a configuração/parametrização do sistema a ser simulado antes e durante a execução da simulação, incluindo, mas não limitado a: conjunto de tarefas, características individuais de cada tarefa, algoritmo de escalonamento, eventos como solicitação/liberação de um mutex, operação de entrada/saída, envio/recebimento de dados, entre outros. Caso alguma modificação não faça sentido ou não possa ser aplicada durante a execução, o usuário precisa ser informado claramente que a modificação não pode ser feita, justificando o motivo.
	3. O software deve sugerir valores padrão para todo os parâmetros de configuração da simulação ou do software em si. Esses valores padrão devem ser sobrescritos por valores indicados pelo usuário, tanto na hora de carregar o arquivo de configuração como também nas telas que permite a modificação dos parâmetros da simulação.
	4. A configuração/parametrização do sistema a ser simulado deve ser carregada a partir de um arquivo texto, formato texto simples (plain text), e deve seguir o seguinte formato:

		```
		
		algoritmo_escalonamento;quantum;qtde_cpus
		
		id;cor;ingresso;duracao;periodo;prazo;lista_eventos
		
		```

		onde:
		
		1. `algoritmo_escalonamento` indica o algoritmo de escalonamento a ser usado na simulação;
		
		2. `quantum` indica o período máximo de tempo que uma tarefa pode executar;
		
		3. `qtde_cpus` é a quantidade de processadores que o sistema possui para executar as tarefas (valores entre 1 e N);
		
		4. `id` é o identificador único da tarefa pode executar;
		
		5. `cor` é cor que identifica a execução da tarefa no formato RGB em Hexadecimal, p.ex. “F0E0D0” indica Red=F0, Green=E0, Blue=D0
		
		6. `ingresso` indica o instante de tempo que a tarefa foi criada;
		
		7. `duracao` indica o tempo de execução da tarefa;
		
		8. `periodo` indica o período no qual uma tarefa é ativada: valores maiores que zero indicam que a tarefa tem ativação periódica a cada “n” ticks de relógio; valor zero indica que a tarefa é aperiódica, ou seja, é ativada apenas uma vez no momento da sua criação; valores menores que zero representam erros no arquivo.
		
		9. `prazo` indica o tempo máximo que uma ocorrência/execução da tarefa deve terminar a sua execução (deadline). O prazo começa a contar a partir do momento que a tarefa for ativada. Caso o tempo de execução da ocorrência/execução da tarefa ultrapasse o prazo (deadline), isso indica um erro e deve ser mostrado no gráfico de gantt. A tarefa que perdeu o prazo continua sendo executada e só termina quando o tempo de execução da tarefa for igual ou maior que a duração da tarefa.
		
		10. `lista_eventos` indica uma lista de eventos que ocorre durante a execução da tarefa.
	
	5. A primeira linha do arquivo de configuração indica parâmetros gerais da simulação ou do sistema operacional. A partir da segunda linha, cada linha indica os parâmetros de uma tarefa do sistema. O arquivo de configuração deve ter pelo menos duas linhas (primeira linha: parâmetros do sistema; a partir da segunda linha: parâmetros de uma tarefa, uma por linha), sendo que não há limite máximo para o número de tarefas a serem executadas no sistema.
	6. Todas as strings contidas no arquivo de configurações devem ser tratas de forma igual para o caso possuírem letras maiúsculas, minúsculas, ou a mistura de ambos. Exemplo: “PRIOP”, “priop” ou “PrioP” deve indicar a mesma configuração: escalonador preemptivo por prioridades.
	7. Qualquer linha do arquivo de configuração pode terminar com o caracter “;” ou não. Os dois casos devem ser tratados no simulador.
	8. O simulador deve conseguir carregar um arquivo de configuração com qualquer nome, a partir de qualquer lugar no sistema de arquivos do computador, incluindo, mas não limitado a: qualquer diretório da partição principal ou qualquer outra partição do disco do computador ou de um disco externo (ex. pendrive). Não é permitido utilizar um arquivo fixo como arquivo de configuração.
	9. A lista de eventos de cada tarefa vai ser tratada no projeto B. No entanto, deve-se atentar para o fato da possibilidade de ocorrência de inúmeros eventos ao longo da execução de uma tarefa.
	10. Caso existam erros de carregamento do arquivo de configuração, ou erros no próprio arquivo de configuração, eles devem ser claramente mostrados ao usuário indicado claramente o motivo do problema. Espaços e linhas em branco não representam erros e devem ser ignorados.
	11. Qualquer erro ao carregar o arquivo de configuração válido (ou seja, que obedeça ao formato estabelecido nos requisitos) ou que impossibilitem carregar qualquer arquivo de configuração válido indicam falha grave no projeto e impedirão a realização da sua demonstração.
	
4. Os seguintes algoritmos de escalonamento devem ser implementados: Rate Monotonic preemptivo (string “RM” no arquivo de configurações), Earliest Deadline First preemptivo (string “EDF” no arquivo de configurações) - ver capítulo “Escalonamento de Tempo-Real” no Moodle.
	1. O usuário deve indicar, antes da simulação, qual é o algoritmo de escalonamento a ser usado;
	2. O mecanismo de implementação do algoritmo de escalonamento deve ser flexível/configurável/parametrizável de modo que novos algoritmos possam ser facilmente incluídos no simulador sem a necessidade de modificar o código da simulação. Idealmente, o escalonador é apenas uma função que retorna qual é a próxima tarefa a ser executada, que pode, inclusive, estar contida em uma biblioteca dinâmica fora do arquivo binário do executável do simulador;
	3. Em caso de empates na escolha da próxima tarefa (para todos os algoritmos), o desempate deve considerar os seguintes critérios, nessa ordem: (1) a tarefa selecionada é a que está executando imediatamente antes do escalonamento ser acionado (para evitar uma troca de contexto para a própria tarefa); (2) o prazo da tarefa; (3) o instante de ingresso da tarefa: quem chegou antes é escolhida; (4) duração da tarefa: duração menor deve se escolhida; (5) sorteio (quando isso acontecer, um elemento gráfico deve ser mostrado no gráfico de gantt no momento em que a tarefa escolhida (re)começar a execução).
	4. No projeto A, a simulação deve suportar somente a execução de tarefas periódicas, sendo que as tarefas aperiódicas serão abordadas no projeto B. Caso exista a indicação de tarefas aperiódicas no projeto A, elas devem ser ignoradas e essa situação deve ser reportada ao usuário de forma clara. Por definição, as tarefas periódicas nunca terminam. No entanto, com objetivo de terminar a simulação, assume-se que uma tarefa periódica termina após ela ter executado 10 vezes.

5. A interface de interação do usuário com o simulador deve ser intuitiva, fácil de entender e usar. Qualquer erro que ocorrer durante o uso do software do simulador deve ser apresentado de forma clara para o usuário indicado o motivo da mensagem de erro ser apresentada.


---

## Projeto B - tarefas aperiódicas/esporádicas e servidores
>Anotações durante o dev

- **tarefas aperiódicas**: `periodo = 0`. São ativadas uma única vez, no
  instante de ingresso, e não possuem intervalo mínimo entre ativações;
- **tarefas esporádicas**: `periodo < 0`. O valor absoluto do período é o
  intervalo mínimo entre duas ativações consecutivas. As ativações são
  informadas em `lista_eventos`, em tempos **relativos ao ingresso** da tarefa:
  `0,4,9,15` significa que, para uma tarefa criada em t=10, as ativações
  ocorrerão em t=10, 14, 19 e 25. A leitura do arquivo verifica se a diferença
  entre duas ativações consecutivas é maior ou igual ao intervalo mínimo;
- **servidores**: tarefas periódicas identificadas pelo prefixo do ID:
  - `BSxx` - Background Server;
  - `PSxx` - Polling Server;
  - `DSxx` - Deferrable Server;
  - `SSxx` - Sporadic Server.

Todos os tipos de servidor recebem a carga aperiódica/esporádica de uma fila
global. Quando um servidor é escalonado, ele retira a tarefa mais prioritária
da fila (política EDF para o algoritmo EDF e FIFO para RM/FCFS) e a executa
usando a sua prioridade e a sua capacidade, tornando-a inacessível aos demais
servidores até terminar ou até a capacidade se esgotar.

### Semântica dos servidores

- **BS (Background)**: não reserva capacidade. Executa a carga aperiódica
  apenas quando nenhuma tarefa periódica ou outro servidor está pronto (menor
  prioridade do sistema).
- **PS (Polling)**: capacidade `C = duracao` restaurada no início de cada
  período `P = periodo`. Se não houver carga pendente quando o servidor seria
  executado, a capacidade restante é perdida e ele só volta no próximo
  período. A carga que chega depois também só é atendida no próximo período.
- **DS (Deferrable)**: capacidade `C` restaurada no início de cada período e
  **preservada** enquanto não for usada. A carga que chega no meio do período
  pode ser atendida imediatamente, até a capacidade acabar.
- **SS (Sporadic)**: capacidade `C` preservada e reabastecida por intervalos
  ativos. O consumo de um intervalo ativo que começou em `t` é reposto em
  `t + P` (ou imediatamente, se esse instante já passou). O reabastecimento é
  mostrado no Gantt por uma cruz verde na linha do servidor.

O campo `duracao` de um servidor representa a sua capacidade `C`; `periodo`
representa `P`; `prazo` é usado na atribuição de prioridades do EDF. Servidores
devem ter `periodo > 0` e `duracao <= periodo`. Os servidores não estão sujeitos
ao limite de 10 ativações das tarefas periódicas: eles permanecem disponíveis
até que toda a carga aperiódica/esporádica e as tarefas periódicas terminem.

Exemplo (`test/caso-teste-rt-b-exemplo.txt`):

```
RM;2;1
t01;0000FF;00;02;10;10;
sS1;000055;0;2;10;10;
Ps02;005500;5;3;15;15;
A01;000099;3;1;0;3;
15;009999;0;2;-10;5;0,11,21,47
```

Nesse exemplo, `sS1` é um servidor SS (C=2, P=10), `Ps02` é um servidor PS
(C=3, P=15), `A01` é aperiódica e `15` é esporádica (intervalo mínimo 10, com
ativações relativas 0, 11, 21 e 47).

### Teste de escalabilidade

Antes de qualquer tarefa ser aceita, `escalonabilidade_avaliar()` verifica:

1. a utilização da carga periódica mais os servidores (exceto BS) contra o
   limite do algoritmo - `n(2^(1/n)-1)` para RM e `1` para EDF, multiplicado
   pela quantidade de CPUs;
2. a demanda das tarefas esporádicas (`C / intervalo_minimo`) contra a
   capacidade total reservada pelos servidores e, adicionalmente, a demanda
   total das ocorrências informadas no cenário contra essa capacidade;
3. a existência de pelo menos um servidor para atender tarefas
   aperiódicas/esporádicas.

Tarefas que não passam são rejeitadas com o motivo indicado no console e não
entram na simulação. O comando `teste` do modo debug executa o mesmo teste
sobre o estado atual sem alterar a simulação; após qualquer `modificar`, o teste
é executado novamente e o usuário é avisado caso a alteração torne o sistema
não escalonável.

### Visualizaçao

No Gantt:

- tarefas periódicas executando usam preenchimento sólido com a cor da tarefa;
- servidores executando usam a cor do servidor com **hachura diagonal**;
- tarefas aperiódicas/esporádicas executando usam a cor da tarefa com
  **linhas claras** e **borda tracejada**;
- a legenda do gráfico mostra todos esses elementos, além das chegadas,
  términos, prazos perdidos, sorteios, desligamentos de CPU, preempções por
  quantum e reabastecimentos do SS.

### Compilação e execução

```bash
make
./build/simulador -c test/caso-teste-rt-b-exemplo.txt  #completa
./build/simulador -d test/caso-teste-rt-b-exemplo.txt  #debug
```

No modo passo a passo, além dos comandos já existentes (`n`, `p`, `s`, `i`,
`m`, `g`, `q`), `teste` para visualizar o teste de escalabilidade. O campo
`capacidade` de um servidor também pode ser alterado com `modificar`.
---

Aluno: Bruno Yamamoto

Repo: https://github.com/ShinjiBruno/simulador_so
