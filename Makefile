# Nome do arquivo executável final
TARGET = build/simulador

# Compilador e flags de compilação (g = debug, Wall/Wextra = avisos de erro).
# -MMD -MP gera arquivos de dependência (.d) para que alterações em headers
# (ex.: task.h) também forcem a recompilação dos .c que os incluem.
CC = gcc
CFLAGS = -Wall -Wextra -g -Iinclude -MMD -MP
# -lm e necessario para pow() em sistemas onde a libm nao e ligada por padrao.
LDLIBS = -lm

# Encontra automaticamente todos os arquivos .c dentro de src/ e das
# bibliotecas internas em lib/ (ex.: lib/queue/queue.c).
SOURCES = $(wildcard src/*.c)
LIB_SOURCES = $(wildcard lib/*/*.c)

# Substitui os caminhos .c por .o em build/ para gerar os objetos
OBJECTS = $(patsubst src/%.c, build/%.o, $(SOURCES)) \
          $(patsubst lib/%.c, build/lib/%.o, $(LIB_SOURCES))

# Arquivos .d de dependências (um por .o)
DEPS = $(OBJECTS:.o=.d)

# Regra padrão executada ao digitar apenas 'make'
all: prepare $(TARGET)

# Garante que o diretório build/ existe antes de compilar
prepare:
	@mkdir -p build

# Linkagem: junta todos os arquivos .o para criar o executável
$(TARGET): $(OBJECTS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

# Compilação: transforma cada arquivo .c em um .o correspondente
build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Compilação das bibliotecas internas (lib/queue, etc.)
build/lib/%.o: lib/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Inclui as regras de dependência geradas automaticamente (se existirem)
-include $(DEPS)

# Regra para limpar os arquivos gerados (útil para recompilar do zero)
# Comando: make clean
clean:
	rm -rf build/

# Regra para compilar e já executar o programa (ex.: make run ARGS="-c test/teste1.txt")
# Comando: make run
run: all
	./$(TARGET)

# Roda os testes automatizados de test/ (Comando: make test)
test: all
	@bash test/run_tests.sh

.PHONY: all prepare clean run test