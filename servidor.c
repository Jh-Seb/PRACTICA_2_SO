/*
 * ============================================================================
 *  servidor.c
 *  Práctica 2 - Sistemas Operativos (UNAL)
 *  Servidor TCP concurrente (un hilo POSIX por cliente) que atiende consultas
 *  sobre el dataset de Spotify track_metadata.csv.
 * ============================================================================
 *
 *  Uso:
 *      ./servidor [puerto] [archivo_csv] [segundos_inactividad]
 *
 *      puerto                Puerto TCP de escucha        (defecto: 5000)
 *      archivo_csv           Dataset a consultar          (defecto: track_metadata.csv)
 *      segundos_inactividad  Cierra clientes que no envían nada en ese tiempo
 *                            0 = sin límite               (defecto: 0)
 *
 *  Arquitectura:
 *
 *      HILO PRINCIPAL (main)
 *        socket() -> setsockopt() -> bind() -> listen()
 *        repetir:
 *            accept()            <- se bloquea hasta que llegue un cliente
 *            malloc(InfoCliente) <- datos propios del nuevo cliente
 *            pthread_create()    <- crea el hilo que lo atenderá
 *            pthread_detach()    <- el hilo liberará solo sus recursos
 *
 *      HILO DE ATENCIÓN (atender_cliente), uno por cliente
 *        enviar BIENVENIDO
 *        repetir:
 *            recibir_linea()     <- recv() se bloquea esperando la solicitud
 *            BUSCAR ... -> leer el CSV línea a línea y enviar resultados
 *            SALIR      -> enviar ADIOS y terminar
 *        close(socket del cliente), actualizar contadores, free(InfoCliente)
 *
 *  Acceso al dataset:
 *      El CSV NUNCA se carga completo en memoria. En cada consulta el hilo
 *      abre el archivo con su propio FILE* (su propio descriptor y su propio
 *      desplazamiento), lo recorre secuencialmente con getline() y lo cierra.
 *      Así los hilos no comparten el archivo abierto y no necesitan
 *      sincronizarse para leerlo.
 *
 *  Datos compartidos entre hilos:
 *      Solo los contadores de estadísticas (clientes activos, totales y
 *      consultas). Se protegen con un mutex.
 * ============================================================================
 */

#include "common.h"

#include <arpa/inet.h>     /* inet_ntop, htons, ntohs, htonl                  */
#include <errno.h>         /* errno y sus códigos (EINTR, EAGAIN, ...)        */
#include <ifaddrs.h>       /* getifaddrs (listar IPs locales)                 */
#include <netinet/in.h>    /* struct sockaddr_in, INADDR_ANY                  */
#include <netinet/tcp.h>   /* TCP_KEEPIDLE, TCP_KEEPINTVL, TCP_KEEPCNT        */
#include <pthread.h>       /* pthread_create, pthread_detach, mutex           */
#include <signal.h>        /* sigaction, sigset_t, pthread_sigmask            */
#include <stdarg.h>        /* va_list para la función registrar()             */
#include <stdio.h>         /* printf, fopen, getline, perror                  */
#include <stdlib.h>        /* malloc, free, strtol, exit                      */
#include <string.h>        /* strcmp, strncmp, strchr, strerror               */
#include <sys/socket.h>    /* socket, bind, listen, accept, setsockopt        */
#include <sys/stat.h>      /* stat (tamaño del archivo CSV)                   */
#include <sys/syscall.h>   /* SYS_gettid                                      */
#include <sys/time.h>      /* struct timeval (SO_RCVTIMEO)                    */
#include <unistd.h>        /* close, getpid, syscall, sleep                   */
#include <ctype.h>         /* tolower                                         */

/* ============================================================================
 *  Tipos de datos
 * ========================================================================= */

/*
 * Información propia de cada cliente conectado.
 * El hilo principal la reserva con malloc() justo después de accept() y se
 * la entrega al hilo de atención, que es el responsable de liberarla con
 * free() cuando termina. Se usa memoria dinámica (y no una variable local
 * de main) porque el hilo principal vuelve inmediatamente a accept() y
 * sobrescribiría una variable local antes de que el hilo nuevo la lea.
 */
typedef struct {
    int  fd;                          /* socket conectado con este cliente   */
    int  id;                          /* número secuencial del cliente       */
    char ip[INET_ADDRSTRLEN];         /* IP del cliente en texto "a.b.c.d"   */
    int  puerto;                      /* puerto origen del cliente           */
} InfoCliente;

/* Criterios de búsqueda que entiende el servidor. */
typedef enum {
    CRITERIO_ARTISTA,
    CRITERIO_GENERO,
    CRITERIO_ID,
    CRITERIO_INVALIDO
} Criterio;

/* ============================================================================
 *  Variables globales
 *  Todos los hilos de un proceso comparten las variables globales.
 * ========================================================================= */

/* Configuración: se escribe una vez en main() ANTES de crear hilos y después
 * solo se lee, por eso no necesita mutex. */
static const char *ruta_csv             = CSV_POR_DEFECTO;
static int         segundos_inactividad = 0;

/* Bandera que pone en 0 el manejador de SIGINT/SIGTERM para detener el
 * ciclo de accept(). `volatile sig_atomic_t` es el tipo garantizado para
 * escribirse de forma segura desde un manejador de señales. */
static volatile sig_atomic_t servidor_activo = 1;

/* Estadísticas compartidas: las modifican TODOS los hilos de atención, así
 * que cada acceso se protege con mutex_estadisticas para evitar condiciones
 * de carrera (dos hilos haciendo "leer-sumar-escribir" a la vez). */
static pthread_mutex_t mutex_estadisticas = PTHREAD_MUTEX_INITIALIZER;
static int  clientes_activos  = 0;
static long clientes_totales  = 0;
static long consultas_totales = 0;

/* ============================================================================
 *  Utilidades generales
 * ========================================================================= */

/*
 * Devuelve el identificador del hilo para el kernel (TID). Es el mismo número
 * que aparece en la columna LWP de `ps -L` y en /proc/<pid>/task/<tid>.
 */
static long obtener_tid(void)
{
    return (long)syscall(SYS_gettid);
}

/*
 * Imprime un mensaje de registro con un prefijo que identifica al cliente y
 * al hilo. flockfile()/funlockfile() bloquean stdout mientras se escribe la
 * línea completa, para que los mensajes de hilos distintos no se mezclen a
 * mitad de línea.
 *   info == NULL  -> mensaje del hilo principal.
 */
static void registrar(const InfoCliente *info, const char *formato, ...)
    __attribute__((format(printf, 2, 3)));

static void registrar(const InfoCliente *info, const char *formato, ...)
{
    va_list args;

    flockfile(stdout);
    if (info != NULL) {
        printf("[SERVIDOR][cliente #%d %s:%d][TID %ld] ",
               info->id, info->ip, info->puerto, obtener_tid());
    } else {
        printf("[SERVIDOR][principal][TID %ld] ", obtener_tid());
    }
    va_start(args, formato);
    vprintf(formato, args);
    va_end(args);
    printf("\n");
    funlockfile(stdout);
}

/*
 * Convierte un texto a número entero validando que sea un número completo y
 * que esté en el rango [minimo, maximo]. Retorna 0 si es válido, -1 si no.
 */
static int convertir_entero(const char *texto, long minimo, long maximo,
                            long *resultado)
{
    char *fin = NULL;
    errno = 0;
    long valor = strtol(texto, &fin, 10);

    if (errno != 0 || fin == texto || *fin != '\0' ||
        valor < minimo || valor > maximo) {
        return -1;
    }
    *resultado = valor;
    return 0;
}

/*
 * Retorna 1 si `texto` contiene a `patron`, sin distinguir mayúsculas de
 * minúsculas (por ejemplo "Hip-Hop" contiene "hop"). Retorna 0 si no.
 */
static int contiene_sin_mayusculas(const char *texto, const char *patron)
{
    size_t largo_patron = strlen(patron);

    if (largo_patron == 0) {
        return 1;                          /* la cadena vacía está en todas  */
    }

    /* Probar cada posición de `texto` como posible inicio del patrón. */
    for (const char *inicio = texto; *inicio != '\0'; inicio++) {
        size_t i = 0;
        while (i < largo_patron && inicio[i] != '\0' &&
               tolower((unsigned char)inicio[i]) ==
               tolower((unsigned char)patron[i])) {
            i++;
        }
        if (i == largo_patron) {
            return 1;                      /* todos los caracteres coinciden */
        }
    }
    return 0;
}

/* ============================================================================
 *  Manejo de señales
 * ========================================================================= */

/*
 * Manejador de SIGINT (Ctrl+C) y SIGTERM (kill). Solo cambia la bandera:
 * dentro de un manejador de señales únicamente es seguro llamar a un grupo
 * reducido de funciones ("async-signal-safe"), y printf no es una de ellas.
 */
static void manejar_senal_terminacion(int senal)
{
    (void)senal;                           /* parámetro no usado             */
    servidor_activo = 0;
}

/*
 * Instala los manejadores de señales del servidor.
 *  - SIGINT / SIGTERM: terminar ordenadamente. Se instalan SIN la bandera
 *    SA_RESTART, de modo que si llegan mientras el hilo principal está
 *    bloqueado en accept(), accept() retorna -1 con errno = EINTR y el ciclo
 *    principal puede revisar la bandera servidor_activo.
 *  - SIGPIPE: se ignora. Si un cliente se desconecta de golpe y el servidor
 *    intenta escribirle, el kernel enviaría SIGPIPE, que por defecto termina
 *    TODO el proceso. Ignorándola, send() simplemente retorna -1 (EPIPE).
 *    (Además enviar_todo() usa MSG_NOSIGNAL: doble protección.)
 * Retorna 0 si todo salió bien, -1 si falló alguna llamada.
 */
static int configurar_senales(void)
{
    struct sigaction accion;

    memset(&accion, 0, sizeof(accion));
    accion.sa_handler = manejar_senal_terminacion;
    sigemptyset(&accion.sa_mask);
    accion.sa_flags = 0;                   /* sin SA_RESTART (ver arriba)    */

    if (sigaction(SIGINT, &accion, NULL) < 0) {
        perror("[SERVIDOR] sigaction(SIGINT)");
        return -1;
    }
    if (sigaction(SIGTERM, &accion, NULL) < 0) {
        perror("[SERVIDOR] sigaction(SIGTERM)");
        return -1;
    }

    accion.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &accion, NULL) < 0) {
        perror("[SERVIDOR] sigaction(SIGPIPE)");
        return -1;
    }
    return 0;
}

/* ============================================================================
 *  Sockets
 * ========================================================================= */

/*
 * Crea el socket de escucha del servidor:
 *   socket()     -> pide al kernel un socket TCP/IPv4; devuelve un descriptor
 *   setsockopt() -> SO_REUSEADDR: permite reiniciar el servidor de inmediato
 *                   aunque queden conexiones viejas en estado TIME_WAIT
 *   bind()       -> asocia el socket a la IP (todas: INADDR_ANY) y al puerto
 *   listen()     -> lo convierte en socket pasivo, listo para aceptar
 * Retorna el descriptor del socket de escucha, o -1 si algo falla.
 */
static int crear_socket_escucha(int puerto)
{
    /* AF_INET = IPv4, SOCK_STREAM = flujo confiable = TCP. */
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("[SERVIDOR] socket");
        return -1;
    }

    int activar = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
                   &activar, sizeof(activar)) < 0) {
        perror("[SERVIDOR] setsockopt(SO_REUSEADDR)");
        close(fd);
        return -1;
    }

    /* Dirección local: cualquier interfaz de red (INADDR_ANY) y el puerto
     * indicado. htonl/htons convierten los números al orden de bytes de la
     * red (big-endian), que es el que exige el protocolo IP. */
    struct sockaddr_in direccion;
    memset(&direccion, 0, sizeof(direccion));
    direccion.sin_family      = AF_INET;
    direccion.sin_addr.s_addr = htonl(INADDR_ANY);
    direccion.sin_port        = htons((unsigned short)puerto);

    if (bind(fd, (struct sockaddr *)&direccion, sizeof(direccion)) < 0) {
        perror("[SERVIDOR] bind");
        close(fd);
        return -1;
    }

    if (listen(fd, BACKLOG) < 0) {
        perror("[SERVIDOR] listen");
        close(fd);
        return -1;
    }

    return fd;
}

/*
 * Configura opciones del socket de un cliente recién aceptado.
 *
 *  - SO_RCVTIMEO (solo si segundos_inactividad > 0): si el cliente no envía
 *    nada en ese tiempo, recv() deja de esperar y retorna -1 con
 *    errno = EAGAIN/EWOULDBLOCK. El hilo lo interpreta como inactividad.
 *
 *  - SO_KEEPALIVE + TCP_KEEPIDLE/INTVL/CNT: si la conexión pasa 30 s sin
 *    tráfico, el kernel envía "sondas" TCP cada 5 s; si 3 sondas seguidas no
 *    obtienen respuesta (el equipo del cliente se apagó o se perdió la red),
 *    el kernel da la conexión por muerta y el recv() bloqueado retorna -1
 *    con errno = ETIMEDOUT. Un cliente vivo pero inactivo SÍ responde a las
 *    sondas (lo hace su kernel), así que no se desconecta por esto.
 *
 *  Los fallos aquí no son graves: se avisan y el cliente se atiende igual.
 */
static void configurar_socket_cliente(const InfoCliente *info)
{
    if (segundos_inactividad > 0) {
        struct timeval espera;
        espera.tv_sec  = segundos_inactividad;
        espera.tv_usec = 0;
        if (setsockopt(info->fd, SOL_SOCKET, SO_RCVTIMEO,
                       &espera, sizeof(espera)) < 0) {
            registrar(info, "Aviso: setsockopt(SO_RCVTIMEO) falló: %s",
                      strerror(errno));
        }
    }

    int activar  = 1;
    int inactivo = 30;    /* segundos sin tráfico antes de la primera sonda  */
    int intervalo = 5;    /* segundos entre sondas                           */
    int sondas   = 3;     /* sondas sin respuesta para declarar la caída     */

    if (setsockopt(info->fd, SOL_SOCKET, SO_KEEPALIVE,
                   &activar, sizeof(activar)) < 0 ||
        setsockopt(info->fd, IPPROTO_TCP, TCP_KEEPIDLE,
                   &inactivo, sizeof(inactivo)) < 0 ||
        setsockopt(info->fd, IPPROTO_TCP, TCP_KEEPINTVL,
                   &intervalo, sizeof(intervalo)) < 0 ||
        setsockopt(info->fd, IPPROTO_TCP, TCP_KEEPCNT,
                   &sondas, sizeof(sondas)) < 0) {
        registrar(info, "Aviso: no se pudo configurar keepalive: %s",
                  strerror(errno));
    }
}

/*
 * Muestra las direcciones IPv4 de las interfaces de red de este equipo, para
 * saber qué IP debe usar el cliente desde otro computador.
 */
static void mostrar_direcciones_locales(int puerto)
{
    struct ifaddrs *lista = NULL;

    if (getifaddrs(&lista) < 0) {
        perror("[SERVIDOR] getifaddrs");
        return;
    }

    printf("[SERVIDOR] Direcciones para conectarse desde un cliente:\n");
    for (struct ifaddrs *actual = lista; actual != NULL;
         actual = actual->ifa_next) {
        if (actual->ifa_addr == NULL ||
            actual->ifa_addr->sa_family != AF_INET) {
            continue;                      /* solo interfaces con IPv4       */
        }
        char ip[INET_ADDRSTRLEN];
        struct sockaddr_in *dir = (struct sockaddr_in *)actual->ifa_addr;
        if (inet_ntop(AF_INET, &dir->sin_addr, ip, sizeof(ip)) != NULL) {
            printf("           %-8s -> ./cliente %s %d\n",
                   actual->ifa_name, ip, puerto);
        }
    }
    freeifaddrs(lista);                    /* liberar la lista dinámica      */
}

/* ============================================================================
 *  Dataset y búsquedas
 * ========================================================================= */

/*
 * Traduce la palabra del protocolo (ARTISTA, GENERO, ID) al valor Criterio.
 */
static Criterio criterio_desde_texto(const char *texto)
{
    if (strcmp(texto, CRIT_ARTISTA) == 0) return CRITERIO_ARTISTA;
    if (strcmp(texto, CRIT_GENERO)  == 0) return CRITERIO_GENERO;
    if (strcmp(texto, CRIT_ID)      == 0) return CRITERIO_ID;
    return CRITERIO_INVALIDO;
}

/* Nombre legible del criterio, para los mensajes de registro. */
static const char *nombre_criterio(Criterio criterio)
{
    switch (criterio) {
        case CRITERIO_ARTISTA: return "artista";
        case CRITERIO_GENERO:  return "género";
        case CRITERIO_ID:      return "id";
        default:               return "inválido";
    }
}

/*
 * Divide una línea del CSV en sus columnas, modificándola en el lugar:
 * cada ',' se reemplaza por '\0' y en `campos[i]` queda un puntero al inicio
 * de la columna i (no se copia texto ni se reserva memoria).
 * También elimina el salto de línea final ("\n" o "\r\n") y cambia cualquier
 * '|' por '/' para que no se confunda con el separador del protocolo.
 * Retorna el número de columnas encontradas.
 * Nota: el dataset no usa comillas ni comas dentro de los campos, por lo que
 * basta con separar por ','.
 */
static int separar_campos_csv(char *linea, char *campos[], int maximo)
{
    /* Quitar "\n" y "\r" del final. */
    size_t largo = strlen(linea);
    while (largo > 0 &&
           (linea[largo - 1] == '\n' || linea[largo - 1] == '\r')) {
        linea[--largo] = '\0';
    }

    /* Proteger el separador del protocolo. */
    for (char *c = linea; *c != '\0'; c++) {
        if (*c == SEPARADOR_CAMPOS) {
            *c = '/';
        }
    }

    int cantidad = 0;
    char *inicio = linea;
    while (cantidad < maximo) {
        campos[cantidad++] = inicio;
        char *coma = strchr(inicio, ',');
        if (coma == NULL) {
            break;                         /* era la última columna          */
        }
        *coma  = '\0';                     /* cortar la columna actual       */
        inicio = coma + 1;                 /* la siguiente empieza después   */
    }
    return cantidad;
}

/*
 * Decide si una fila (ya separada en campos) cumple el criterio de búsqueda.
 *   ARTISTA y GENERO: el campo CONTIENE el término (sin importar mayúsculas)
 *   ID:               el track_id es EXACTAMENTE igual al término
 */
static int fila_coincide(Criterio criterio, char *campos[],
                         const char *termino)
{
    switch (criterio) {
        case CRITERIO_ARTISTA:
            return contiene_sin_mayusculas(campos[CAMPO_ARTISTA], termino);
        case CRITERIO_GENERO:
            return contiene_sin_mayusculas(campos[CAMPO_GENERO], termino);
        case CRITERIO_ID:
            return strcmp(campos[CAMPO_ID], termino) == 0;
        default:
            return 0;
    }
}

/*
 * Atiende una solicitud BUSCAR: recorre el CSV desde disco, línea por línea,
 * y envía al cliente cada coincidencia como un mensaje REG (máximo
 * MAX_RESULTADOS). Al final envía FIN <enviados> <total> o NADA.
 *
 * Memoria: solo hay en RAM UNA línea del archivo a la vez (el buffer de
 * getline), sin importar el tamaño del dataset.
 *
 * Retorna 0 si la respuesta se envió completa, -1 si falló un envío (el
 * cliente se desconectó en mitad de la respuesta).
 */
static int procesar_busqueda(const InfoCliente *info, Criterio criterio,
                             const char *termino)
{
    /* Cada consulta abre su propio FILE*: descriptor y posición de lectura
     * propios del hilo; no hay estado del archivo compartido entre hilos. */
    FILE *archivo = fopen(ruta_csv, "r");
    if (archivo == NULL) {
        registrar(info, "Error al abrir '%s': %s", ruta_csv, strerror(errno));
        return enviar_linea(info->fd,
                            RESP_ERROR " No se pudo abrir el dataset en el servidor");
    }

    char   *linea     = NULL;   /* getline reserva (y agranda) este buffer   */
    size_t  capacidad = 0;      /* tamaño actual del buffer de getline       */
    int     enviados  = 0;      /* registros transmitidos al cliente         */
    long    total     = 0;      /* coincidencias encontradas en el archivo   */
    int     resultado = 0;      /* 0 = ok, -1 = falló un envío               */

    /* La primera línea es la cabecera (nombres de columnas): se descarta. */
    if (getline(&linea, &capacidad, archivo) != -1) {

        /* Recorrido secuencial del archivo. */
        while (getline(&linea, &capacidad, archivo) != -1) {
            char *campos[NUM_CAMPOS];

            if (separar_campos_csv(linea, campos, NUM_CAMPOS) != NUM_CAMPOS) {
                continue;                  /* fila mal formada: se ignora    */
            }
            if (!fila_coincide(criterio, campos, termino)) {
                continue;
            }

            total++;
            if (enviados < MAX_RESULTADOS) {
                if (enviar_linea(info->fd, RESP_REGISTRO " %s|%s|%s|%s|%s|%s|%s",
                                 campos[CAMPO_ID], campos[CAMPO_TITULO],
                                 campos[CAMPO_ARTISTA], campos[CAMPO_GENERO],
                                 campos[CAMPO_FECHA], campos[CAMPO_EXPLICITO],
                                 campos[CAMPO_DURACION]) < 0) {
                    registrar(info, "Error enviando resultados: %s",
                              strerror(errno));
                    resultado = -1;
                    break;
                }
                enviados++;
            }

            if (criterio == CRITERIO_ID) {
                break;                     /* el ID es único: no seguir      */
            }
        }
    }

    if (ferror(archivo)) {
        registrar(info, "Error de lectura en el dataset");
    }

    free(linea);                           /* liberar el buffer de getline   */
    if (fclose(archivo) != 0) {
        registrar(info, "Aviso: fclose falló: %s", strerror(errno));
    }

    if (resultado < 0) {
        return -1;                         /* el cliente ya no está          */
    }

    registrar(info, "Búsqueda por %s \"%s\": %ld coincidencias, %d enviadas",
              nombre_criterio(criterio), termino, total, enviados);

    /* Mensaje de cierre de la respuesta. */
    if (total == 0) {
        return enviar_linea(info->fd, RESP_NADA);
    }
    return enviar_linea(info->fd, RESP_FIN " %d %ld", enviados, total);
}

/* ============================================================================
 *  Hilo de atención a un cliente
 * ========================================================================= */

/*
 * Función que ejecuta cada hilo creado con pthread_create(). Recibe un
 * puntero genérico (void *) que en realidad apunta a un InfoCliente.
 *
 * Mantiene la conversación con su cliente hasta que:
 *   a) el cliente envía SALIR                     -> desconexión normal
 *   b) recv() retorna 0                           -> desconexión remota
 *   c) recv()/send() fallan (ECONNRESET, EPIPE,
 *      ETIMEDOUT...)                              -> desconexión inesperada
 *   d) vence el tiempo de inactividad (EAGAIN)    -> cierre por inactividad
 *   e) llega un mensaje demasiado largo           -> error de protocolo
 * En TODOS los casos sale del ciclo y ejecuta la misma limpieza final:
 * close() del socket, actualizar contadores y free() de InfoCliente.
 */
static void *atender_cliente(void *argumento)
{
    InfoCliente *info = (InfoCliente *)argumento;

    LectorLineas lector;                   /* buffer de recepción PROPIO     */
    char linea[MAX_LINEA_PROTOCOLO];       /* solicitud actual (pila propia) */
    char motivo[160] = "desconocido";      /* causa del fin de la conexión   */
    int  continuar   = 1;

    lector_iniciar(&lector, info->fd);
    registrar(info, "Hilo de atención iniciado");

    /* Saludo inicial: confirma al cliente que un hilo ya lo está atendiendo. */
    if (enviar_linea(info->fd, RESP_BIENVENIDO " %d Servidor de consultas Spotify listo",
                     info->id) < 0) {
        snprintf(motivo, sizeof(motivo),
                 "desconexión inesperada al saludar: %s", strerror(errno));
        continuar = 0;
    }

    while (continuar) {
        /* Aquí el hilo se BLOQUEA (dentro de recv) hasta que llegue una
         * línea completa del cliente. Mientras espera no consume CPU. */
        int estado = recibir_linea(&lector, linea, sizeof(linea));

        if (estado == LINEA_CERRADA) {
            /* recv() devolvió 0: el cliente cerró su lado del socket sin
             * enviar SALIR (por ejemplo, el proceso terminó con Ctrl+C y el
             * kernel del cliente cerró el socket enviando FIN). */
            snprintf(motivo, sizeof(motivo),
                     "desconexión remota (recv() devolvió 0)");
            break;
        }

        if (estado == LINEA_ERROR) {
            int error = errno;             /* guardar errno antes de usarlo  */
            if (error == EAGAIN || error == EWOULDBLOCK) {
                /* Venció SO_RCVTIMEO: el cliente no envió nada a tiempo. */
                snprintf(motivo, sizeof(motivo),
                         "inactividad (%d s sin solicitudes)",
                         segundos_inactividad);
                enviar_linea(info->fd, RESP_ADIOS
                             " Conexion cerrada por inactividad");
            } else {
                /* ECONNRESET: el cliente abortó la conexión (RST).
                 * ETIMEDOUT:  keepalive detectó que el equipo no responde. */
                snprintf(motivo, sizeof(motivo),
                         "desconexión inesperada (recv: %s)", strerror(error));
            }
            break;
        }

        if (estado == LINEA_LARGA) {
            enviar_linea(info->fd, RESP_ADIOS " Mensaje demasiado largo");
            snprintf(motivo, sizeof(motivo),
                     "error de protocolo (línea de más de %d bytes)",
                     MAX_LINEA_PROTOCOLO);
            break;
        }

        /* ---- estado == LINEA_OK: interpretar la solicitud -------------- */
        registrar(info, "Solicitud recibida: \"%s\"", linea);

        /* Comando SALIR: terminación controlada pedida por el cliente. */
        if (strcmp(linea, CMD_SALIR) == 0) {
            enviar_linea(info->fd, RESP_ADIOS " Hasta luego");
            snprintf(motivo, sizeof(motivo),
                     "desconexión normal (orden SALIR)");
            break;
        }

        /* Comando BUSCAR <criterio> <término>. */
        size_t largo_cmd = strlen(CMD_BUSCAR);
        if (strncmp(linea, CMD_BUSCAR, largo_cmd) == 0 &&
            linea[largo_cmd] == ' ') {

            char *texto_criterio = linea + largo_cmd + 1;
            char *espacio        = strchr(texto_criterio, ' ');

            if (espacio == NULL || espacio[1] == '\0') {
                if (enviar_linea(info->fd, RESP_ERROR
                        " Formato: BUSCAR <ARTISTA|GENERO|ID> <texto>") < 0) {
                    snprintf(motivo, sizeof(motivo),
                             "desconexión inesperada (send: %s)",
                             strerror(errno));
                    break;
                }
                continue;
            }

            *espacio = '\0';               /* separar criterio y término     */
            const char *termino = espacio + 1;
            Criterio criterio   = criterio_desde_texto(texto_criterio);

            if (criterio == CRITERIO_INVALIDO) {
                if (enviar_linea(info->fd, RESP_ERROR
                        " Criterio desconocido: %s", texto_criterio) < 0) {
                    snprintf(motivo, sizeof(motivo),
                             "desconexión inesperada (send: %s)",
                             strerror(errno));
                    break;
                }
                continue;
            }

            /* Contador compartido: sección crítica protegida por el mutex. */
            pthread_mutex_lock(&mutex_estadisticas);
            consultas_totales++;
            pthread_mutex_unlock(&mutex_estadisticas);

            if (procesar_busqueda(info, criterio, termino) < 0) {
                snprintf(motivo, sizeof(motivo),
                         "desconexión inesperada (send: %s)", strerror(errno));
                break;
            }
            continue;
        }

        /* Cualquier otra cosa: comando desconocido. La conexión sigue. */
        if (enviar_linea(info->fd, RESP_ERROR " Comando desconocido") < 0) {
            snprintf(motivo, sizeof(motivo),
                     "desconexión inesperada (send: %s)", strerror(errno));
            break;
        }
    }

    /* ---- Limpieza: se ejecuta SIEMPRE, sin importar cómo terminó -------- */

    /* Cerrar el socket de ESTE cliente. El socket de escucha sigue abierto
     * en el hilo principal, así que el servidor sigue aceptando clientes. */
    if (close(info->fd) < 0) {
        registrar(info, "Aviso: close() falló: %s", strerror(errno));
    }

    pthread_mutex_lock(&mutex_estadisticas);
    clientes_activos--;
    int activos_restantes = clientes_activos;
    pthread_mutex_unlock(&mutex_estadisticas);

    registrar(info, "Conexión finalizada. Motivo: %s. Clientes activos: %d",
              motivo, activos_restantes);

    free(info);                            /* liberar lo reservado en main   */
    return NULL;                           /* fin del hilo                   */
}

/* ============================================================================
 *  Programa principal (hilo principal)
 * ========================================================================= */

static void mostrar_uso(const char *programa)
{
    fprintf(stderr,
            "Uso: %s [puerto] [archivo_csv] [segundos_inactividad]\n"
            "  puerto               1-65535 (defecto %d)\n"
            "  archivo_csv          dataset (defecto %s)\n"
            "  segundos_inactividad 0 = sin límite (defecto 0)\n",
            programa, PUERTO_POR_DEFECTO, CSV_POR_DEFECTO);
}

int main(int argc, char *argv[])
{
    int puerto = PUERTO_POR_DEFECTO;

    /* stdout con buffer por líneas: cada registro aparece de inmediato aunque
     * la salida se redirija a un archivo. */
    setvbuf(stdout, NULL, _IOLBF, 0);

    /* ---------------- 1. Argumentos de línea de comandos ----------------- */
    if (argc > 4) {
        mostrar_uso(argv[0]);
        return EXIT_FAILURE;
    }
    if (argc > 1) {
        long valor;
        if (convertir_entero(argv[1], 1, 65535, &valor) < 0) {
            fprintf(stderr, "[SERVIDOR] Puerto inválido: %s\n", argv[1]);
            mostrar_uso(argv[0]);
            return EXIT_FAILURE;
        }
        puerto = (int)valor;
    }
    if (argc > 2) {
        ruta_csv = argv[2];
    }
    if (argc > 3) {
        long valor;
        if (convertir_entero(argv[3], 0, 86400, &valor) < 0) {
            fprintf(stderr, "[SERVIDOR] Tiempo de inactividad inválido: %s\n",
                    argv[3]);
            mostrar_uso(argv[0]);
            return EXIT_FAILURE;
        }
        segundos_inactividad = (int)valor;
    }

    /* ---------------- 2. Verificar el dataset ---------------------------- */
    /* Se comprueba al arrancar que el archivo existe y se puede abrir, para
     * no descubrir el problema hasta la primera consulta. No se lee aún. */
    struct stat info_archivo;
    if (stat(ruta_csv, &info_archivo) < 0) {
        fprintf(stderr, "[SERVIDOR] No se encuentra el dataset '%s': %s\n",
                ruta_csv, strerror(errno));
        return EXIT_FAILURE;
    }
    FILE *prueba = fopen(ruta_csv, "r");
    if (prueba == NULL) {
        fprintf(stderr, "[SERVIDOR] No se puede abrir '%s': %s\n",
                ruta_csv, strerror(errno));
        return EXIT_FAILURE;
    }
    fclose(prueba);

    /* ---------------- 3. Señales ----------------------------------------- */
    if (configurar_senales() < 0) {
        return EXIT_FAILURE;
    }

    /* ---------------- 4. Socket de escucha ------------------------------- */
    int fd_escucha = crear_socket_escucha(puerto);
    if (fd_escucha < 0) {
        return EXIT_FAILURE;
    }

    printf("[SERVIDOR] PID %d escuchando en el puerto TCP %d (socket de escucha fd=%d)\n",
           (int)getpid(), puerto, fd_escucha);
    printf("[SERVIDOR] Dataset: %s (%lld bytes en disco, se lee por líneas)\n",
           ruta_csv, (long long)info_archivo.st_size);
    if (segundos_inactividad > 0) {
        printf("[SERVIDOR] Tiempo máximo de inactividad por cliente: %d s\n",
               segundos_inactividad);
    } else {
        printf("[SERVIDOR] Sin límite de inactividad por cliente\n");
    }
    mostrar_direcciones_locales(puerto);
    printf("[SERVIDOR] Presione Ctrl+C para detener el servidor.\n");

    /* Conjunto de señales que los hilos de atención NO deben recibir. Los
     * hilos heredan la máscara de señales del hilo que los crea; bloqueando
     * SIGINT/SIGTERM justo antes de pthread_create() y restaurando después,
     * los hilos nuevos nacen con esas señales bloqueadas y el kernel se las
     * entrega siempre al hilo principal (el que está en accept()). */
    sigset_t senales_terminacion, mascara_anterior;
    sigemptyset(&senales_terminacion);
    sigaddset(&senales_terminacion, SIGINT);
    sigaddset(&senales_terminacion, SIGTERM);

    /* Solo el hilo principal usa este contador: no necesita mutex. */
    int siguiente_id = 1;

    /* ---------------- 5. Ciclo de aceptación ----------------------------- */
    while (servidor_activo) {
        registrar(NULL, "Esperando conexiones en accept()...");

        struct sockaddr_in dir_cliente;
        socklen_t largo_dir = sizeof(dir_cliente);

        /* accept() BLOQUEA al hilo principal hasta que haya una conexión
         * completa en la cola de listen(). Devuelve un descriptor NUEVO,
         * distinto del de escucha, conectado solo con ese cliente. */
        int fd_cliente = accept(fd_escucha, (struct sockaddr *)&dir_cliente,
                                &largo_dir);
        if (fd_cliente < 0) {
            if (errno == EINTR) {
                continue;                  /* señal: revisar servidor_activo */
            }
            perror("[SERVIDOR] accept");
            if (errno == EMFILE || errno == ENFILE) {
                sleep(1);                  /* sin descriptores libres: esperar */
            }
            continue;                      /* un fallo no detiene el servidor */
        }

        /* Reservar la información del cliente en memoria dinámica. */
        InfoCliente *info = malloc(sizeof(InfoCliente));
        if (info == NULL) {
            perror("[SERVIDOR] malloc");
            close(fd_cliente);
            continue;
        }
        info->fd     = fd_cliente;
        info->id     = siguiente_id++;
        info->puerto = ntohs(dir_cliente.sin_port);
        if (inet_ntop(AF_INET, &dir_cliente.sin_addr,
                      info->ip, sizeof(info->ip)) == NULL) {
            snprintf(info->ip, sizeof(info->ip), "desconocida");
        }

        configurar_socket_cliente(info);

        /* Contar el cliente ANTES de crear el hilo (si se hiciera dentro del
         * hilo, un hilo muy rápido podría restar antes de sumar). */
        pthread_mutex_lock(&mutex_estadisticas);
        clientes_activos++;
        clientes_totales++;
        int activos = clientes_activos;
        pthread_mutex_unlock(&mutex_estadisticas);

        registrar(NULL, "Conexión aceptada de %s:%d -> fd=%d, cliente #%d "
                  "(clientes activos: %d)",
                  info->ip, info->puerto, fd_cliente, info->id, activos);

        /* Crear el hilo de atención con SIGINT/SIGTERM bloqueadas. */
        pthread_t hilo;
        pthread_sigmask(SIG_BLOCK, &senales_terminacion, &mascara_anterior);
        int error = pthread_create(&hilo, NULL, atender_cliente, info);
        pthread_sigmask(SIG_SETMASK, &mascara_anterior, NULL);

        /* OJO: las funciones pthread_* NO usan errno; devuelven directamente
         * el código de error (0 = éxito). */
        if (error != 0) {
            fprintf(stderr, "[SERVIDOR] pthread_create: %s\n", strerror(error));
            close(fd_cliente);
            free(info);
            pthread_mutex_lock(&mutex_estadisticas);
            clientes_activos--;
            pthread_mutex_unlock(&mutex_estadisticas);
            continue;
        }

        /* Hilo "desacoplado": cuando termine, el sistema liberará sus
         * recursos (pila, descriptor del hilo) automáticamente, sin que el
         * hilo principal tenga que esperarlo con pthread_join(). */
        error = pthread_detach(hilo);
        if (error != 0) {
            fprintf(stderr, "[SERVIDOR] pthread_detach: %s\n", strerror(error));
        }
    }

    /* ---------------- 6. Terminación del servidor ------------------------ */
    printf("\n");
    registrar(NULL, "Señal de terminación recibida. Cerrando socket de escucha...");

    /* Cerrar el socket de ESCUCHA: a partir de aquí nadie más puede
     * conectarse (el kernel rechaza los intentos con RST). */
    if (close(fd_escucha) < 0) {
        perror("[SERVIDOR] close(socket de escucha)");
    }

    /* Copiar las estadísticas dentro de la sección crítica e imprimirlas
     * fuera de ella (el mutex debe retenerse el menor tiempo posible). */
    pthread_mutex_lock(&mutex_estadisticas);
    long total_clientes  = clientes_totales;
    long total_consultas = consultas_totales;
    int  aun_conectados  = clientes_activos;
    pthread_mutex_unlock(&mutex_estadisticas);

    registrar(NULL, "Clientes atendidos: %ld | Consultas: %ld | Aún conectados: %d",
              total_clientes, total_consultas, aun_conectados);

    /* Al retornar de main() el proceso termina: el kernel finaliza los hilos
     * que sigan vivos y cierra todos los descriptores abiertos (los clientes
     * conectados verán recv() == 0). */
    registrar(NULL, "Servidor finalizado.");
    return EXIT_SUCCESS;
}
