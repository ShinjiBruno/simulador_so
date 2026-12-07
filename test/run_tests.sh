#!/usr/bin/env bash
# Testes automatizados do simulador (executar a partir da raiz: make test).
# Cada caso roda o binario sobre um arquivo de test/ e confere a saida.
# Arquivos grandes (linha longa e >1024 tarefas) sao gerados em um diretorio
# temporario para nao poluir o repositorio.

BIN=${BIN:-./build/simulador}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
FALHAS=0
TOTAL=0

ok()   { TOTAL=$((TOTAL+1)); echo "  [ok]    $1"; }
falha() { TOTAL=$((TOTAL+1)); FALHAS=$((FALHAS+1)); echo "  [FALHA] $1"; }

# contem <descricao> <texto> <padrao>
contem() { if grep -qF -- "$3" <<<"$2"; then ok "$1"; else falha "$1 (esperado: '$3')"; fi; }
# nao_contem <descricao> <texto> <padrao>
nao_contem() { if grep -qF -- "$3" <<<"$2"; then falha "$1 (inesperado: '$3')"; else ok "$1"; fi; }

# roda em modo debug com uma sequencia de comandos (um por argumento)
debug() { local f=$1; shift; printf '%s\n' "$@" q | "$BIN" -d -o "$TMP/g.svg" "$f" 2>&1; }

echo "== 1. Todos os arquivos de test/ carregam e terminam (modo completo)"
for f in test/*.txt; do
    out=$(timeout 30 "$BIN" -c -o "$TMP/g.svg" "$f" 2>&1); rc=$?
    case "$f" in
        *erro_*|*min_invalido*|*teste_deadline.txt)
            [ $rc -ne 0 ] && ok "$f rejeitado com erro claro" || falha "$f deveria falhar";;
        *) [ $rc -eq 0 ] && ok "$f" || falha "$f (rc=$rc)";;
    esac
    grep -q "limite de .* ticks atingido" <<<"$out" && falha "$f atingiu MAX_TICKS"
done

echo "== 2. Parser: campos extras, eventos invalidos, padroes, sem limites"
contem "campo extra na 1a linha" "$("$BIN" -c test/teste_erro_campos_gerais.txt)" "conteudo extra '5'"
contem "8o campo na tarefa" "$("$BIN" -c test/teste_erro_campos_tarefa.txt)" "mais de 7 campos"
contem "lista_eventos invalida em periodica" "$("$BIN" -c test/teste_erro_eventos.txt)" "evento 'abc' invalido"
out=$("$BIN" -c -o "$TMP/g.svg" test/teste_padroes.txt)
contem "padroes nos parametros gerais" "$out" "usando valor(es) padrao: quantum=2, qtde_cpus=1"
contem "padroes nos campos da tarefa" "$out" "cor=E6194B, ingresso=0, periodo=10, prazo=10"
contem "linha de comando sobrescreve o arquivo" \
    "$("$BIN" -c -a fcfs -q 3 -n 2 -o "$TMP/g.svg" test/teste1.txt)" "algoritmo=FCFS quantum=3 cpus=2"

{ echo "RM;2;1"; echo "SS1;0000FF;0;2;10;10;"; printf 's1;FF0000;0;1;-5;5;'
  for i in $(seq 0 6999); do printf '%d,' $((i*5)); done; echo "35000"; } > "$TMP/longa.txt"
contem "linha > 32 KB (7001 ocorrencias)" "$(debug "$TMP/longa.txt")" "ocorrencias=7001"

{ echo "RM;2;1"; for i in $(seq 1 1100); do echo "t$i;00FF00;0;1;200000;200000;"; done; } > "$TMP/muitas.txt"
contem "mais de 1024 tarefas" "$(debug "$TMP/muitas.txt")" "1100 periodica(s)"

echo "== 3. Undo (prev) restaura exatamente o estado do prompt"
f=test/caso-teste-rt-b-exemplo.txt
out=$(debug $f s n n n s n p s)
a=$(awk '/^\[tick 3\] > /{n++} n==1' <<<"$out" | grep "^'" | head -20)
b=$(awk '/^\[tick 3\] > /{n++} n==3' <<<"$out" | grep "^'" | head -20)
[ -n "$a" ] && [ "$a" == "$b" ] && ok "estado em t=3 identico apos next+prev" || falha "estado em t=3 difere apos prev"
out=$(debug $f s n p s)
a=$(awk '/^\[tick 0\] > /{n++} n==1' <<<"$out" | grep "^'")
b=$(awk '/^\[tick 0\] > /{n++} n==3' <<<"$out" | grep "^'")
[ "$a" == "$b" ] && ok "estado em t=0 identico apos next+prev" || falha "estado em t=0 difere apos prev"
n=$(grep -c '<polygon[^>]*fill="#2e7d32"' "$TMP/g.svg")   # 1 = apenas a legenda
[ "$n" -eq 1 ] && ok "nenhum evento no SVG apos voltar a t=0" || falha "SVG em t=0 ainda tem $((n-1)) chegada(s)"
# mesmo processo: estado em t=12, volta 6 ticks e avanca de novo (inclui sorteio em t=10)
out=$(debug $f n n n n n n n n n n n n s p p p p p p n n n n n n s)
c=$(awk '/^\[tick 12\] > /{n++} n==1' <<<"$out" | grep "^'")
d=$(awk '/^\[tick 12\] > /{n++} n==3' <<<"$out" | grep "^'")
[ -n "$c" ] && [ "$c" == "$d" ] && ok "prev/next repetidos reproduzem o mesmo estado (t=12)" || falha "estado em t=12 difere apos prev/next"

echo "== 4. Deadline detectado no instante exato"
out=$(debug test/teste_deadline_exato.txt n n n)
contem "perda de prazo em t=2 (C=3, D=2)" "$out" "[t=2 PRAZO PERDIDO a1"

echo "== 5. Escalonador: sorteio, prazo 0, quantum"
out=$(debug test/teste_sorteio.txt n)
nao_contem "sem sorteio falso quando uma tarefa vence sem empate" "$out" "sorteio"
"$BIN" -c -o "$TMP/q.svg" test/teste_quantum_unico.txt > /dev/null
n=$(grep -c 'stroke="#ef6c00" stroke-width="3"' "$TMP/q.svg")
[ "$n" -eq 1 ] && ok "sem EVT_QUANTUM espurio com tarefa unica" || falha "EVT_QUANTUM espurio ($((n-1)) marcadores)"
"$BIN" -c -o "$TMP/q.svg" test/teste_quantum.txt > /dev/null
n=$(grep -c 'stroke="#ef6c00" stroke-width="3"' "$TMP/q.svg")
[ "$n" -gt 1 ] && ok "EVT_QUANTUM mantido quando ha troca de tarefa" || falha "EVT_QUANTUM ausente"

echo "== 6. Preempcao multiprocessada desaloja a CPU de menor prioridade"
out=$(debug test/teste_preempcao_multicpu.txt n n n n)
contem "T0 assume a CPU1 (de T2) e T1 continua na CPU0" "$out" "    T2 | 11.|"
contem "T0 executa na CPU1" "$out" "    T0 |   1|"
contem "T1 nao e desalojada" "$out" "    T1 |0000|"

echo "== 7. Debug: CPU desligada religada, config, inclusao de tarefas"
out=$(debug test/teste_cpu_religada.txt n "m t2 estado 2" n n "i t2")
contem "CPU desligada religada" "$out" "CPU 1 religada"
contem "tarefa progride na CPU religada" "$out" "restante=1"
out=$(debug test/teste1.txt n "a t9;FF00FF;;1;20;20" "a t10;FF00FF;;9;10;10" "c cpus 2" "c algoritmo edf" n n s p p p s)
contem "tarefa incluida apos teste" "$out" "Tarefa 't9' (tarefa periodica) aceita"
contem "tarefa rejeitada no teste" "$out" "Tarefa 't10' REJEITADA"
contem "CPUs alteradas" "$out" "Quantidade de CPUs alterada para 2"
contem "undo desfaz inclusao" "$(awk '/^\[tick 0\] > /{n++} n>=2' <<<"$out")" "'3' [tarefa periodica] estado=INATIVO"
out=$(debug test/teste1.txt "i 6")
contem "tarefa rejeitada fora do simulador" "$out" "foi rejeitada pelo teste"
"$BIN" -c -o "$TMP/r.svg" test/teste1.txt > /dev/null
nao_contem "rejeitada nao aparece no Gantt" "$(cat "$TMP/r.svg")" 'text-anchor="end">6</text>'

echo "== 8. Escalonabilidade"
contem "D < C rejeitada" "$("$BIN" -c test/teste_deadline.txt)" "duracao (6) maior que o prazo (5)"
contem "FCFS nao usa limite RM" "$("$BIN" -c -o "$TMP/g.svg" test/teste_quantum.txt)" "limite FCFS"
contem "multiprocessador usa teste global" "$("$BIN" -c -o "$TMP/g.svg" test/teste_b_multicpu.txt)" "EDF global"
contem "sem trava apos rejeicao (FCFS)" "$("$BIN" -c -o "$TMP/g.svg" test/teste3.txt)" "  9        tarefa periodica               C=3"

echo "== 9. Eventos de sincronizacao"
out=$(debug test/teste_sync_eventos.txt n n n n n n n n n n n n)
contem "inversao: t1 suspensa aguardando mutex" "$out" "    t1 |  #00"
contem "mutex entregue a t1 no unlock" "$out" "[t=3 lock mutex 0 t1]"
contem "E/S suspende 3 ticks" "$out" "    t3 |......0###00|"
contem "recebimento apos envio" "$out" "[t=11 recebimento canal 1 t4]"
contem "impasse detectado" "$(debug test/teste_impasse.txt n n n n)" "IMPASSE (deadlock) detectado no tick 4"

echo
echo "Resultado: $((TOTAL-FALHAS))/$TOTAL testes passaram."
[ $FALHAS -eq 0 ]
