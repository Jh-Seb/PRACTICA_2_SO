# =============================================================================
#  Makefile - Práctica 2 Sistemas Operativos (UNAL)
#  Sockets, hilos y comunicación cliente-servidor en Linux
# =============================================================================
#
#  make              Compila servidor, cliente y generador de dataset
#  make servidor     Compila solo el servidor
#  make cliente      Compila solo el cliente
#  make dataset      Genera dataset_grande.csv (1 000 000 de filas, ~70 MB)
#  make clean        Borra ejecutables y archivos objeto
#  make limpiar-todo Además borra dataset_grande.csv
#
#  Cliente y servidor son ejecutables SEPARADOS. El servidor se enlaza con
#  soporte de hilos POSIX mediante la opción -pthread.
# =============================================================================

CC      = gcc

# -Wall -Wextra   : activar casi todas las advertencias del compilador
# -std=c11        : estándar C11
# -D_GNU_SOURCE   : habilita funciones POSIX/GNU (getline, getaddrinfo,
#                   syscall, flockfile, getifaddrs, TCP_KEEPIDLE, ...)
# -g              : incluye información de depuración (útil con gdb/strace)
CFLAGS  = -Wall -Wextra -std=c11 -D_GNU_SOURCE -g

# Opción para compilar y enlazar con la biblioteca de hilos POSIX (pthreads).
HILOS   = -pthread

EJECUTABLES = servidor cliente generar_dataset

# Número de filas del dataset grande (se puede cambiar: make dataset FILAS=500000)
FILAS = 1000000

# -----------------------------------------------------------------------------
# Regla por defecto
# -----------------------------------------------------------------------------
all: $(EJECUTABLES)

# -----------------------------------------------------------------------------
# Servidor: servidor.c + protocolo.c, enlazado con pthreads
# -----------------------------------------------------------------------------
servidor: servidor.o protocolo.o
	$(CC) $(CFLAGS) $(HILOS) -o $@ servidor.o protocolo.o

servidor.o: servidor.c common.h
	$(CC) $(CFLAGS) $(HILOS) -c servidor.c -o $@

# -----------------------------------------------------------------------------
# Cliente: cliente.c + protocolo.c (no necesita hilos)
# -----------------------------------------------------------------------------
cliente: cliente.o protocolo.o
	$(CC) $(CFLAGS) -o $@ cliente.o protocolo.o

cliente.o: cliente.c common.h
	$(CC) $(CFLAGS) -c cliente.c -o $@

# -----------------------------------------------------------------------------
# Módulo común de protocolo. Se compila con -pthread porque se enlaza dentro
# del servidor multihilo (y no afecta al cliente).
# -----------------------------------------------------------------------------
protocolo.o: protocolo.c common.h
	$(CC) $(CFLAGS) $(HILOS) -c protocolo.c -o $@

# -----------------------------------------------------------------------------
# Generador de datasets grandes
# -----------------------------------------------------------------------------
generar_dataset: generar_dataset.c
	$(CC) $(CFLAGS) -o $@ generar_dataset.c

dataset: generar_dataset
	./generar_dataset dataset_grande.csv $(FILAS)

# -----------------------------------------------------------------------------
# Limpieza
# -----------------------------------------------------------------------------
clean:
	rm -f $(EJECUTABLES) *.o

limpiar-todo: clean
	rm -f dataset_grande.csv

.PHONY: all clean limpiar-todo dataset
