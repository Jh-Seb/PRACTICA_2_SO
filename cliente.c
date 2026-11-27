/*
 * ============================================================================
 *  cliente.c
 *  Práctica 2 - Sistemas Operativos (UNAL)
 *  Cliente TCP con interfaz de línea de comandos para consultar el dataset de
 *  Spotify que expone el servidor.
 * ============================================================================
 *
 *  Uso:
 *      ./cliente [servidor] [puerto]
 *
 *      servidor  Dirección IP (ej. 192.168.1.20) o nombre (ej. pc-lab3)
 *      puerto    Puerto TCP del servidor (ej. 5000)
 *
 *  Si no se pasan como argumentos, el programa los solicita por teclado.
 *
 *  Flujo:
 *      getaddrinfo()  -> traduce el nombre/IP y el puerto a una dirección
 *      socket()       -> crea el socket TCP del cliente
 *      connect()      -> establece la conexión (three-way handshake)
 *      recibir BIENVENIDO
 *      repetir: menú -> send(BUSCAR ...) -> recv(REG ... / FIN / NADA / ERR)
 *      SALIR -> recibir ADIOS -> close()
 *
 *  Varias consultas se hacen sobre la MISMA conexión TCP; solo se cierra al
 *  elegir "Salir" (o si el servidor cierra o falla la red).
 * ============================================================================
 */

#include "common.h"

#include <arpa/inet.h>     /* inet_ntop, ntohs                               */
#include <errno.h>         /* errno                                          */
#include <netdb.h>         /* getaddrinfo, freeaddrinfo, gai_strerror        */
#include <netinet/in.h>    /* struct sockaddr_in                             */
#include <signal.h>        /* signal, SIGPIPE                                */
#include <stdio.h>         /* printf, fgets                                  */
#include <stdlib.h>        /* exit, strtol                                   */
#include <string.h>        /* strlen, strcmp, strncmp, strchr                */
#include <sys/socket.h>    /* socket, connect, getsockname, getpeername      */
#include <unistd.h>        /* close, getpid                                  */
#include <ctype.h>         /* isspace                                        */

/* Longitud máxima del término de búsqueda que se acepta por teclado. Se deja
 * margen para que "BUSCAR GENERO <término>\n" quepa en MAX_LINEA_PROTOCOLO. */
#define MAX_TERMINO 200

/* ============================================================================
 *  Entrada por teclado
 * ========================================================================= */

/*
 * Quita espacios en blanco al inicio y al final de `texto` (en el lugar).
 */
static void recortar_espacios(char *texto)
{
    /* Final: retroceder mientras haya espacios. */
    size_t largo = strlen(texto);
    while (largo > 0 && isspace((unsigned char)texto[largo - 1])) {
        texto[--largo] = '\0';
    }

    /* Inicio: contar espacios y desplazar el resto hacia la izquierda. */
    size_t inicio = 0;
    while (texto[inicio] != '\0' && isspace((unsigned char)texto[inicio])) {
        inicio++;
    }
    if (inicio > 0) {
        memmove(texto, texto + inicio, largo - inicio + 1);  /* +1: '\0' */
    }
}

/*
 * Muestra `mensaje` y lee una línea del teclado en `destino` (sin el '\n').
 * Si el usuario escribe más de lo que cabe, se descarta el sobrante para que
 * no contamine la siguiente lectura.
 * Retorna 0 si se leyó algo, -1 si se llegó al fin de la entrada (Ctrl+D).
 */
static int leer_teclado(const char *mensaje, char *destino, size_t tam)
{
    printf("%s", mensaje);
    fflush(stdout);                        /* mostrar el mensaje ya mismo    */

    if (fgets(destino, (int)tam, stdin) == NULL) {
        return -1;                         /* EOF o error de lectura         */
    }

    char *salto = strchr(destino, '\n');
    if (salto != NULL) {
        *salto = '\0';                     /* quitar el salto de línea       */
    } else {
        /* No había '\n': la línea era más larga que el buffer. Descartar
         * los caracteres restantes hasta el fin de línea. */
        int c;
        while ((c = getchar()) != '\n' && c != EOF) {
            /* descartar */
        }
    }

    recortar_espacios(destino);
    return 0;
}

/* ============================================================================
 *  Red
 * ========================================================================= */

/*
 * Resuelve `servidor` (IP o nombre) y `puerto` con getaddrinfo(), crea un
 * socket TCP y se conecta. getaddrinfo() puede devolver varias direcciones
 * (por ejemplo, un nombre con varias IP); se prueban en orden hasta que una
 * funcione.
 * Retorna el descriptor del socket conectado, o -1 si no fue posible.
 */
static int conectar_servidor(const char *servidor, const char *puerto)
{
    struct addrinfo pistas;
    struct addrinfo *resultados = NULL;

    memset(&pistas, 0, sizeof(pistas));
    pistas.ai_family   = AF_INET;          /* IPv4                           */
    pistas.ai_socktype = SOCK_STREAM;      /* TCP                            */

    int error = getaddrinfo(servidor, puerto, &pistas, &resultados);
    if (error != 0) {
        /* getaddrinfo no usa errno: su error se traduce con gai_strerror. */
        fprintf(stderr, "[CLIENTE] No se pudo resolver '%s': %s\n",
                servidor, gai_strerror(error));
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *actual = resultados; actual != NULL;
         actual = actual->ai_next) {

        fd = socket(actual->ai_family, actual->ai_socktype,
                    actual->ai_protocol);
        if (fd < 0) {
            perror("[CLIENTE] socket");
            continue;
        }

        /* connect() bloquea hasta que el saludo TCP termina (o falla).
         * Errores típicos: ECONNREFUSED (nadie escucha en ese puerto),
         * ETIMEDOUT / EHOSTUNREACH (equipo inalcanzable o firewall). */
        if (connect(fd, actual->ai_addr, actual->ai_addrlen) == 0) {
            break;                         /* conectado                      */
        }

        perror("[CLIENTE] connect");
        close(fd);
        fd = -1;
    }

    freeaddrinfo(resultados);              /* liberar la lista dinámica      */
    return fd;
}

/*
 * Imprime la dirección y el puerto de ambos extremos de la conexión. Útil
 * para compararlos con lo que muestran `ss -tnp` o `lsof -i` en cada equipo.
 */
static void mostrar_extremos(int fd)
{
    struct sockaddr_in local, remoto;
    socklen_t largo_local  = sizeof(local);
    socklen_t largo_remoto = sizeof(remoto);
    char ip_local[INET_ADDRSTRLEN]  = "?";
    char ip_remoto[INET_ADDRSTRLEN] = "?";

    if (getsockname(fd, (struct sockaddr *)&local, &largo_local) == 0) {
        inet_ntop(AF_INET, &local.sin_addr, ip_local, sizeof(ip_local));
    }
    if (getpeername(fd, (struct sockaddr *)&remoto, &largo_remoto) == 0) {
        inet_ntop(AF_INET, &remoto.sin_addr, ip_remoto, sizeof(ip_remoto));
    }

    printf("[CLIENTE] Conexión TCP establecida (fd=%d): %s:%d  ->  %s:%d\n",
           fd, ip_local, ntohs(local.sin_port),
           ip_remoto, ntohs(remoto.sin_port));
}

/* ============================================================================
 *  Presentación de resultados
 * ========================================================================= */

/*
 * Muestra un registro recibido en un mensaje "REG c1|c2|...|c7".
 * `datos` apunta al texto que sigue a "REG " y se modifica en el lugar
 * (cada '|' se reemplaza por '\0').
 */
static void mostrar_registro(char *datos, int numero)
{
    char *campos[NUM_CAMPOS];
    int   cantidad = 0;
    char *inicio   = datos;

    while (cantidad < NUM_CAMPOS) {
        campos[cantidad++] = inicio;
        char *separador = strchr(inicio, SEPARADOR_CAMPOS);
        if (separador == NULL) {
            break;
        }
        *separador = '\0';
        inicio = separador + 1;
    }

    if (cantidad != NUM_CAMPOS) {
        printf("  (registro con formato inesperado: %s)\n", datos);
        return;
    }

    /* Duración: milisegundos -> minutos:segundos. */
    long milis    = strtol(campos[CAMPO_DURACION], NULL, 10);
    long segundos = milis / 1000;

    printf("---------------------------------------------------- #%d\n", numero);
    printf("  ID:          %s\n", campos[CAMPO_ID]);
    printf("  Título:      %s\n", campos[CAMPO_TITULO]);
    printf("  Artista:     %s\n", campos[CAMPO_ARTISTA]);
    printf("  Género:      %s\n", campos[CAMPO_GENERO]);
    printf("  Lanzamiento: %s\n", campos[CAMPO_FECHA]);
    printf("  Explícita:   %s\n",
           strcmp(campos[CAMPO_EXPLICITO], "1") == 0 ? "Sí" : "No");
    printf("  Duración:    %ld:%02ld min\n", segundos / 60, segundos % 60);
}

/*
 * Lee y muestra la respuesta completa del servidor a una consulta BUSCAR.
 * La respuesta es una secuencia de cero o más líneas REG seguida de una
 * línea que la termina: FIN, NADA o ERR.
 * Retorna 0 si la respuesta terminó bien (la conexión sigue disponible) o
 * -1 si la conexión se perdió o el servidor la cerró.
 */
static int recibir_respuesta(LectorLineas *lector)
{
    char linea[MAX_LINEA_PROTOCOLO];
    int  recibidos = 0;

    for (;;) {
        /* Bloquea hasta que llegue una línea completa del servidor. */
        int estado = recibir_linea(lector, linea, sizeof(linea));

        if (estado == LINEA_CERRADA) {
            printf("\n[CLIENTE] El servidor cerró la conexión.\n");
            return -1;
        }
        if (estado == LINEA_ERROR) {
            perror("\n[CLIENTE] Error recibiendo del servidor (recv)");
            return -1;
        }
        if (estado == LINEA_LARGA) {
            printf("\n[CLIENTE] Respuesta del servidor demasiado larga.\n");
            return -1;
        }

        /* REG <campos> : un resultado más; seguir leyendo. */
        if (strncmp(linea, RESP_REGISTRO " ", strlen(RESP_REGISTRO) + 1) == 0) {
            recibidos++;
            mostrar_registro(linea + strlen(RESP_REGISTRO) + 1, recibidos);
            continue;
        }

        /* FIN <enviados> <total> : la respuesta terminó. */
        if (strncmp(linea, RESP_FIN " ", strlen(RESP_FIN) + 1) == 0) {
            int  enviados = 0;
            long total    = 0;
            if (sscanf(linea + strlen(RESP_FIN) + 1, "%d %ld",
                       &enviados, &total) != 2) {
                printf("\n[CLIENTE] Mensaje FIN mal formado: %s\n", linea);
                return 0;
            }
            printf("----------------------------------------------------\n");
            if (total > enviados) {
                printf("[RESULTADO] Se muestran %d de %ld coincidencias "
                       "(límite del servidor: %d).\n",
                       enviados, total, MAX_RESULTADOS);
            } else {
                printf("[RESULTADO] Total de coincidencias: %ld.\n", total);
            }
            return 0;
        }

        /* NADA : la búsqueda no tuvo resultados. */
        if (strcmp(linea, RESP_NADA) == 0) {
            printf("\n[RESULTADO] No se encontraron registros para esa consulta.\n");
            return 0;
        }

        /* ERR <mensaje> : la solicitud fue rechazada, la conexión sigue. */
        if (strncmp(linea, RESP_ERROR, strlen(RESP_ERROR)) == 0) {
            printf("\n[ERROR DEL SERVIDOR] %s\n", linea + strlen(RESP_ERROR));
            return 0;
        }

        /* ADIOS <motivo> : el servidor está cerrando la conexión. */
        if (strncmp(linea, RESP_ADIOS, strlen(RESP_ADIOS)) == 0) {
            printf("\n[CLIENTE] El servidor cerró la sesión:%s\n",
                   linea + strlen(RESP_ADIOS));
            return -1;
        }

        printf("[CLIENTE] Mensaje desconocido del servidor: %s\n", linea);
    }
}

/* ============================================================================
 *  Programa principal
 * ========================================================================= */

static void mostrar_menu(void)
{
    printf("\n=========== CONSULTA DE MÚSICA SPOTIFY (TCP) ===========\n");
    printf("  1. Buscar canciones por artista\n");
    printf("  2. Buscar canciones por género\n");
    printf("  3. Buscar canción por ID (track_id)\n");
    printf("  4. Salir (cerrar la conexión)\n");
}

int main(int argc, char *argv[])
{
    char servidor[256];
    char puerto[16];

    /* Si el servidor cerró la conexión y se intenta escribir, el kernel
     * enviaría SIGPIPE y terminaría el cliente sin mensaje. Se ignora para
     * poder informar el error. (enviar_todo() además usa MSG_NOSIGNAL.) */
    signal(SIGPIPE, SIG_IGN);

    printf("[CLIENTE] PID %d\n", (int)getpid());

    /* ---------------- 1. Dirección y puerto del servidor ----------------- */
    if (argc > 3) {
        fprintf(stderr, "Uso: %s [servidor] [puerto]\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (argc >= 2) {
        snprintf(servidor, sizeof(servidor), "%s", argv[1]);
    } else if (leer_teclado("IP o nombre del servidor: ", servidor,
                            sizeof(servidor)) < 0 || servidor[0] == '\0') {
        fprintf(stderr, "[CLIENTE] Se requiere la dirección del servidor.\n");
        return EXIT_FAILURE;
    }

    if (argc == 3) {
        snprintf(puerto, sizeof(puerto), "%s", argv[2]);
    } else {
        char sugerido[64];
        snprintf(sugerido, sizeof(sugerido), "Puerto del servidor [%d]: ",
                 PUERTO_POR_DEFECTO);
        if (leer_teclado(sugerido, puerto, sizeof(puerto)) < 0 ||
            puerto[0] == '\0') {
            snprintf(puerto, sizeof(puerto), "%d", PUERTO_POR_DEFECTO);
        }
    }

    /* ---------------- 2. Conexión TCP ------------------------------------ */
    printf("[CLIENTE] Conectando con %s:%s ...\n", servidor, puerto);
    int fd = conectar_servidor(servidor, puerto);
    if (fd < 0) {
        fprintf(stderr, "[CLIENTE] No fue posible conectarse. Verifique la IP, "
                        "el puerto, que el servidor esté en ejecución y el firewall.\n");
        return EXIT_FAILURE;
    }
    mostrar_extremos(fd);

    LectorLineas lector;
    lector_iniciar(&lector, fd);

    /* ---------------- 3. Saludo del servidor ----------------------------- */
    char linea[MAX_LINEA_PROTOCOLO];
    int  estado = recibir_linea(&lector, linea, sizeof(linea));
    if (estado != LINEA_OK ||
        strncmp(linea, RESP_BIENVENIDO, strlen(RESP_BIENVENIDO)) != 0) {
        fprintf(stderr, "[CLIENTE] El servidor no envió el saludo esperado.\n");
        close(fd);
        return EXIT_FAILURE;
    }
    printf("[CLIENTE] Servidor: %s\n", linea);

    /* ---------------- 4. Ciclo de consultas ------------------------------ */
    int conexion_viva = 1;                 /* 0 si el servidor/red falló     */

    while (conexion_viva) {
        char opcion[16];
        mostrar_menu();
        if (leer_teclado("Seleccione una opción: ", opcion, sizeof(opcion)) < 0) {
            printf("\n[CLIENTE] Fin de la entrada estándar.\n");
            break;                         /* Ctrl+D: salir ordenadamente    */
        }

        const char *criterio = NULL;
        const char *pregunta = NULL;

        if (strcmp(opcion, "1") == 0) {
            criterio = CRIT_ARTISTA;
            pregunta = "Nombre (o parte) del artista: ";
        } else if (strcmp(opcion, "2") == 0) {
            criterio = CRIT_GENERO;
            pregunta = "Género (o parte, ej. pop, rock, hip): ";
        } else if (strcmp(opcion, "3") == 0) {
            criterio = CRIT_ID;
            pregunta = "ID exacto de la canción (ej. track_0001): ";
        } else if (strcmp(opcion, "4") == 0) {
            break;                         /* salir del ciclo -> SALIR       */
        } else {
            printf("[CLIENTE] Opción inválida.\n");
            continue;
        }

        char termino[MAX_TERMINO + 1];
        if (leer_teclado(pregunta, termino, sizeof(termino)) < 0) {
            printf("\n[CLIENTE] Fin de la entrada estándar.\n");
            break;
        }
        if (termino[0] == '\0') {
            printf("[CLIENTE] El término de búsqueda no puede estar vacío.\n");
            continue;
        }

        /* Enviar la solicitud: "BUSCAR <CRITERIO> <término>\n". */
        if (enviar_linea(fd, CMD_BUSCAR " %s %s", criterio, termino) < 0) {
            perror("[CLIENTE] Error enviando la consulta (send)");
            conexion_viva = 0;
            break;
        }

        /* Recibir y mostrar la respuesta completa. */
        if (recibir_respuesta(&lector) < 0) {
            conexion_viva = 0;
        }
    }

    /* ---------------- 5. Cierre controlado ------------------------------- */
    if (conexion_viva) {
        /* Avisar al servidor que terminamos y esperar su confirmación. */
        if (enviar_linea(fd, CMD_SALIR) < 0) {
            perror("[CLIENTE] Error enviando SALIR (send)");
        } else if (recibir_linea(&lector, linea, sizeof(linea)) == LINEA_OK) {
            printf("[CLIENTE] Servidor: %s\n", linea);
        }
    }

    if (close(fd) < 0) {
        perror("[CLIENTE] close");
        return EXIT_FAILURE;
    }
    printf("[CLIENTE] Conexión cerrada. Fin del programa.\n");
    return conexion_viva ? EXIT_SUCCESS : EXIT_FAILURE;
}
