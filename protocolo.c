/*
 * ============================================================================
 *  protocolo.c
 *  Práctica 2 - Sistemas Operativos (UNAL)
 * ============================================================================
 *
 *  Funciones de bajo nivel para enviar y recibir mensajes del protocolo sobre
 *  un socket TCP. Las usan tanto el cliente como el servidor.
 *
 *  Problema que resuelve este módulo:
 *  ----------------------------------
 *  TCP NO conserva los límites de los mensajes. Si el emisor hace
 *
 *        send("BUSCAR ID track_0001\n")   y luego   send("SALIR\n")
 *
 *  el receptor puede obtener, en llamadas sucesivas a recv(), cosas como:
 *
 *        "BUSCAR ID tra"   y luego   "ck_0001\nSALIR\n"
 *    o   "BUSCAR ID track_0001\nSALIR\n"  (todo junto en un solo recv)
 *
 *  Por eso:
 *   - enviar_todo() repite send() hasta que TODOS los bytes salen, porque
 *     send() puede aceptar solo una parte de los datos.
 *   - recibir_linea() acumula bytes en un buffer y solo entrega un mensaje
 *     cuando encuentra el delimitador '\n'. Lo que sobre se guarda para la
 *     siguiente llamada.
 *
 *  Depuración opcional:
 *  --------------------
 *  Si se ejecuta el programa con la variable de entorno DEPURAR=1, por ejemplo
 *      DEPURAR=1 ./servidor
 *  cada recv() imprime en stderr cuántos bytes devolvió. Sirve para demostrar
 *  en la sustentación que un recv() no corresponde con un send().
 * ============================================================================
 */

#include "common.h"

#include <errno.h>        /* errno, EINTR                                    */
#include <stdarg.h>       /* va_list, va_start, va_end (funciones variádicas)*/
#include <stdio.h>        /* vsnprintf, fprintf                              */
#include <stdlib.h>       /* getenv                                          */
#include <string.h>       /* memchr, memcpy, memmove                         */
#include <sys/socket.h>   /* send, recv, MSG_NOSIGNAL                        */

/* ----------------------------------------------------------------------------
 *  depuracion_activa
 *  Devuelve 1 si la variable de entorno DEPURAR vale "1", 0 en otro caso.
 *  Se consulta cada vez (getenv solo LEE el entorno del proceso, por lo que
 *  varios hilos pueden llamarla a la vez sin problema; ningún hilo de este
 *  programa modifica el entorno).
 * ------------------------------------------------------------------------- */
static int depuracion_activa(void)
{
    const char *valor = getenv("DEPURAR");
    return (valor != NULL && strcmp(valor, "1") == 0) ? 1 : 0;
}

/* ----------------------------------------------------------------------------
 *  enviar_todo
 *  Envía exactamente `n` bytes de `datos` por el socket `fd`.
 *
 *  send() puede enviar MENOS bytes de los pedidos (por ejemplo si el buffer
 *  de envío del kernel está casi lleno), así que se repite en un ciclo hasta
 *  completar. Se usa la bandera MSG_NOSIGNAL para que, si el otro extremo ya
 *  cerró la conexión, send() retorne -1 con errno = EPIPE en lugar de que el
 *  kernel envíe la señal SIGPIPE, cuya acción por defecto es MATAR el proceso
 *  (lo que tumbaría el servidor completo por culpa de un solo cliente).
 *
 *  Retorna 0 si se enviaron todos los bytes, -1 si hubo un error (errno queda
 *  con la causa: EPIPE, ECONNRESET, etc.).
 * ------------------------------------------------------------------------- */
int enviar_todo(int fd, const void *datos, size_t n)
{
    const char *p = (const char *)datos;   /* posición del próximo byte      */
    size_t pendientes = n;                 /* bytes que faltan por enviar    */

    while (pendientes > 0) {
        ssize_t enviados = send(fd, p, pendientes, MSG_NOSIGNAL);

        if (enviados < 0) {
            if (errno == EINTR) {
                /* Una señal interrumpió la llamada antes de enviar nada:
                 * no es un error real, se vuelve a intentar. */
                continue;
            }
            return -1;                     /* error real: EPIPE, ECONNRESET… */
        }

        /* Se enviaron `enviados` bytes: avanzar el puntero y descontarlos. */
        p          += enviados;
        pendientes -= (size_t)enviados;
    }
    return 0;
}

/* ----------------------------------------------------------------------------
 *  enviar_linea
 *  Arma un mensaje con formato tipo printf (por ejemplo
 *  enviar_linea(fd, "FIN %d %d", 3, 10)), le añade '\n' y lo envía completo.
 *
 *  Si el texto formateado no cabe en MAX_LINEA_PROTOCOLO - 1 bytes se trunca,
 *  pero SIEMPRE termina en '\n' para que el receptor pueda delimitarlo.
 *
 *  Retorna 0 si se envió la línea, -1 si falló el envío.
 * ------------------------------------------------------------------------- */
int enviar_linea(int fd, const char *formato, ...)
{
    char linea[MAX_LINEA_PROTOCOLO];

    /* Procesar la lista variable de argumentos ("...") con vsnprintf. */
    va_list args;
    va_start(args, formato);
    int escritos = vsnprintf(linea, sizeof(linea) - 1, formato, args);
    va_end(args);

    if (escritos < 0) {
        return -1;                         /* error de formato (muy raro)    */
    }

    /* vsnprintf devuelve cuántos caracteres HABRÍA escrito sin límite; si
     * es mayor que el espacio disponible, el texto quedó truncado. Se deja
     * espacio para el '\n' (por eso se pasó sizeof(linea) - 1). */
    size_t longitud = (size_t)escritos;
    if (longitud > sizeof(linea) - 2) {
        longitud = sizeof(linea) - 2;
    }

    linea[longitud]     = '\n';            /* delimitador de fin de mensaje  */
    linea[longitud + 1] = '\0';            /* fin de cadena (no se envía)    */

    return enviar_todo(fd, linea, longitud + 1);
}

/* ----------------------------------------------------------------------------
 *  lector_iniciar
 *  Deja el lector listo para leer del socket `fd`, con el buffer vacío.
 * ------------------------------------------------------------------------- */
void lector_iniciar(LectorLineas *lector, int fd)
{
    lector->fd     = fd;
    lector->usados = 0;
}

/* ----------------------------------------------------------------------------
 *  recibir_linea
 *  Entrega en `destino` la próxima línea completa que llegue por el socket.
 *
 *  Algoritmo:
 *    1. Buscar un '\n' en los bytes que ya están en el buffer.
 *    2. Si hay uno: copiar la línea a `destino`, quitar esos bytes del buffer
 *       (moviendo el resto al inicio) y retornar LINEA_OK.
 *    3. Si no hay: llamar a recv() para traer más bytes y volver al paso 1.
 *
 *  recv() es BLOQUEANTE: si todavía no han llegado datos, el hilo que lo
 *  llama queda dormido (estado S en `ps`) dentro del kernel, sin consumir
 *  CPU, hasta que lleguen bytes, el otro extremo cierre la conexión, ocurra
 *  un error o venza el tiempo máximo configurado con SO_RCVTIMEO.
 *
 *  Valores de retorno:
 *    LINEA_OK       se copió una línea en destino
 *    LINEA_CERRADA  recv() devolvió 0: el otro extremo cerró ordenadamente
 *    LINEA_ERROR    recv() devolvió -1 (errno indica la causa: ECONNRESET,
 *                   ETIMEDOUT, EAGAIN si venció SO_RCVTIMEO, ...)
 *    LINEA_LARGA    se llenó el buffer sin encontrar '\n' (o la línea no
 *                   cabe en destino): mensaje inválido para el protocolo
 * ------------------------------------------------------------------------- */
int recibir_linea(LectorLineas *lector, char *destino, size_t tam_destino)
{
    for (;;) {
        /* --- Paso 1: ¿ya hay una línea completa en el buffer? ------------ */
        char *fin = memchr(lector->buffer, '\n', lector->usados);

        if (fin != NULL) {
            /* Longitud de la línea SIN el '\n'. */
            size_t longitud = (size_t)(fin - lector->buffer);

            /* Bytes que ocupa la línea CON el '\n' (los que hay que quitar). */
            size_t consumidos = longitud + 1;

            /* Tolerar finales de línea estilo Windows/telnet ("\r\n"). */
            if (longitud > 0 && lector->buffer[longitud - 1] == '\r') {
                longitud--;
            }

            /* ¿Cabe la línea (más el '\0') en el arreglo del llamador? */
            if (longitud + 1 > tam_destino) {
                return LINEA_LARGA;
            }

            /* --- Paso 2: entregar la línea ------------------------------- */
            memcpy(destino, lector->buffer, longitud);
            destino[longitud] = '\0';      /* convertirla en cadena de C     */

            /* Desplazar al inicio del buffer los bytes que sobran (pueden
             * ser el comienzo del siguiente mensaje). memmove se usa porque
             * el origen y el destino se solapan. */
            lector->usados -= consumidos;
            memmove(lector->buffer, lector->buffer + consumidos,
                    lector->usados);
            return LINEA_OK;
        }

        /* --- No hay '\n'. Si el buffer está lleno, la línea es demasiado
         *     larga y nunca podremos completarla. ------------------------ */
        if (lector->usados == sizeof(lector->buffer)) {
            return LINEA_LARGA;
        }

        /* --- Paso 3: pedir más bytes al kernel --------------------------- */
        ssize_t recibidos = recv(lector->fd,
                                 lector->buffer + lector->usados,
                                 sizeof(lector->buffer) - lector->usados,
                                 0);

        if (recibidos > 0) {
            if (depuracion_activa()) {
                fprintf(stderr,
                        "[DEPURAR] recv() en fd %d devolvió %zd bytes\n",
                        lector->fd, recibidos);
            }
            lector->usados += (size_t)recibidos;
            continue;                      /* volver a buscar el '\n'        */
        }

        if (recibidos == 0) {
            /* 0 bytes = "fin de archivo": el otro extremo cerró su lado de
             * la conexión (envió un segmento TCP con la bandera FIN). */
            return LINEA_CERRADA;
        }

        /* recibidos < 0 */
        if (errno == EINTR) {
            continue;                      /* interrumpido por una señal     */
        }
        return LINEA_ERROR;                /* errno conserva la causa        */
    }
}
