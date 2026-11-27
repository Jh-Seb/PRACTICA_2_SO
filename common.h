/*
 * ============================================================================
 *  common.h
 *  Práctica 2 - Sistemas Operativos (UNAL)
 *  Sockets, hilos y comunicación cliente-servidor en Linux
 * ============================================================================
 *
 *  Este archivo de cabecera es compartido por el cliente y por el servidor.
 *  Contiene todo lo que ambos programas deben conocer "por igual" para poder
 *  entenderse a través de la red:
 *
 *    1. Valores por defecto (puerto, archivo CSV, límites de tamaño).
 *    2. Las palabras clave del PROTOCOLO de aplicación (qué texto significa
 *       "buscar", "salir", "registro", "fin", etc.).
 *    3. La estructura LectorLineas, que permite reconstruir mensajes completos
 *       a partir del flujo de bytes de TCP.
 *    4. Las declaraciones (prototipos) de las funciones de red implementadas
 *       en protocolo.c, que usan tanto el cliente como el servidor.
 *
 *  Si se cambia algo aquí (por ejemplo una palabra del protocolo) hay que
 *  recompilar AMBOS programas con `make`, porque los dos dependen de este
 *  archivo.
 *
 *  ---------------------------------------------------------------------------
 *  RESUMEN DEL PROTOCOLO (texto plano, un mensaje por línea terminada en '\n')
 *  ---------------------------------------------------------------------------
 *
 *  Cliente -> Servidor:
 *      BUSCAR ARTISTA <texto>     Canciones cuyo artista CONTIENE <texto>
 *      BUSCAR GENERO <texto>      Canciones cuyo género CONTIENE <texto>
 *      BUSCAR ID <texto>          Canción cuyo track_id ES EXACTAMENTE <texto>
 *      SALIR                      Orden de terminación controlada
 *
 *  Servidor -> Cliente:
 *      BIENVENIDO <id> <mensaje>  Saludo inicial al aceptar la conexión
 *      REG <c1>|<c2>|...|<c7>     Un registro encontrado (7 campos con '|')
 *      FIN <enviados> <total>     Fin de la respuesta a una búsqueda
 *      NADA                       La búsqueda no produjo resultados
 *      ERR <mensaje>              Error en la solicitud (la conexión SIGUE)
 *      ADIOS <motivo>             El servidor va a cerrar la conexión
 *
 *  Como TCP es un FLUJO de bytes (no respeta "mensajes"), el carácter '\n'
 *  es el que marca dónde termina cada mensaje. Ver recibir_linea().
 * ============================================================================
 */

/*
 * "Include guard": evita que el contenido se procese dos veces si el archivo
 * se incluye más de una vez dentro de la misma unidad de compilación.
 */
#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>     /* size_t */
#include <sys/types.h>  /* ssize_t */

/* ----------------------------------------------------------------------------
 *  Valores por defecto y límites
 * ------------------------------------------------------------------------- */

/* Puerto TCP en el que escucha el servidor si no se indica otro. */
#define PUERTO_POR_DEFECTO 5000

/* Archivo CSV que usa el servidor si no se indica otro. */
#define CSV_POR_DEFECTO "track_metadata.csv"

/*
 * Longitud máxima (en bytes, incluyendo el '\n') de una línea del protocolo.
 * Si llega una línea más larga se considera un error de protocolo.
 * También es el tamaño del buffer interno del LectorLineas.
 */
#define MAX_LINEA_PROTOCOLO 1024

/*
 * Máximo de registros que el servidor envía por consulta. El servidor sigue
 * recorriendo el archivo para contar el total de coincidencias, pero solo
 * transmite las primeras MAX_RESULTADOS para no inundar al cliente
 * (por ejemplo, "BUSCAR GENERO pop" sobre un millón de filas).
 */
#define MAX_RESULTADOS 25

/*
 * Tamaño de la cola de conexiones pendientes que se pasa a listen().
 * Son conexiones que ya completaron el saludo TCP (three-way handshake)
 * pero que el hilo principal todavía no ha retirado con accept().
 */
#define BACKLOG 16

/* Número de columnas que tiene cada fila del dataset CSV. */
#define NUM_CAMPOS 7

/* ----------------------------------------------------------------------------
 *  Palabras clave del protocolo
 *  (se definen una sola vez para que cliente y servidor usen el mismo texto)
 * ------------------------------------------------------------------------- */

/* Comandos que envía el cliente */
#define CMD_BUSCAR       "BUSCAR"
#define CMD_SALIR        "SALIR"

/* Criterios de búsqueda (segunda palabra de un comando BUSCAR) */
#define CRIT_ARTISTA     "ARTISTA"
#define CRIT_GENERO      "GENERO"
#define CRIT_ID          "ID"

/* Respuestas que envía el servidor */
#define RESP_BIENVENIDO  "BIENVENIDO"
#define RESP_REGISTRO    "REG"
#define RESP_FIN         "FIN"
#define RESP_NADA        "NADA"
#define RESP_ERROR       "ERR"
#define RESP_ADIOS       "ADIOS"

/* Separador de campos dentro de un mensaje REG */
#define SEPARADOR_CAMPOS '|'

/* ----------------------------------------------------------------------------
 *  Índices de las columnas del CSV (track_metadata.csv)
 *  track_id,track_title,artist_name,genre,release_date,is_explicit,duration_ms
 * ------------------------------------------------------------------------- */
enum {
    CAMPO_ID = 0,        /* track_id      */
    CAMPO_TITULO,        /* track_title   */
    CAMPO_ARTISTA,       /* artist_name   */
    CAMPO_GENERO,        /* genre         */
    CAMPO_FECHA,         /* release_date  */
    CAMPO_EXPLICITO,     /* is_explicit   */
    CAMPO_DURACION       /* duration_ms   */
};

/* ----------------------------------------------------------------------------
 *  Lector de líneas sobre un socket TCP
 * ------------------------------------------------------------------------- */

/*
 * TCP entrega un flujo continuo de bytes: un solo recv() puede traer medio
 * mensaje, un mensaje exacto o varios mensajes pegados. Esta estructura
 * guarda los bytes que ya llegaron pero que todavía no forman una línea
 * completa, para que la siguiente llamada a recibir_linea() los aproveche.
 *
 * Cada conexión debe tener SU PROPIO LectorLineas (en el servidor, cada hilo
 * declara el suyo como variable local, por lo que no se comparte).
 */
typedef struct {
    int    fd;                              /* descriptor del socket          */
    char   buffer[MAX_LINEA_PROTOCOLO];     /* bytes recibidos pendientes     */
    size_t usados;                          /* cuántos bytes válidos hay      */
} LectorLineas;

/* Valores de retorno de recibir_linea() */
#define LINEA_OK        1   /* se obtuvo una línea completa                  */
#define LINEA_CERRADA   0   /* el otro extremo cerró la conexión (recv == 0) */
#define LINEA_ERROR    -1   /* recv() falló; la causa queda en errno         */
#define LINEA_LARGA    -2   /* la línea excede MAX_LINEA_PROTOCOLO           */

/* ----------------------------------------------------------------------------
 *  Funciones implementadas en protocolo.c
 * ------------------------------------------------------------------------- */

/*
 * Envía exactamente n bytes por el socket fd, repitiendo send() las veces
 * que sea necesario. Retorna 0 si todo se envió y -1 si hubo error.
 */
int enviar_todo(int fd, const void *datos, size_t n);

/*
 * Construye una línea con formato estilo printf, le agrega '\n' al final y la
 * envía completa con enviar_todo(). Retorna 0 si tuvo éxito y -1 si falló.
 */
int enviar_linea(int fd, const char *formato, ...)
    __attribute__((format(printf, 2, 3)));

/* Prepara un LectorLineas vacío asociado al socket fd. */
void lector_iniciar(LectorLineas *lector, int fd);

/*
 * Copia en `destino` la siguiente línea completa recibida por el socket (sin
 * el '\n' ni un posible '\r' final). Bloquea hasta que haya una línea
 * completa, se cierre la conexión o ocurra un error.
 * Retorna LINEA_OK, LINEA_CERRADA, LINEA_ERROR o LINEA_LARGA.
 */
int recibir_linea(LectorLineas *lector, char *destino, size_t tam_destino);

#endif /* COMMON_H */
