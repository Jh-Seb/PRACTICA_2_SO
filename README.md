# Práctica 2: Sockets, hilos y comunicación cliente-servidor en Linux

**Universidad Nacional de Colombia — Ingeniería de Sistemas**
**Asignatura:** Sistemas Operativos

**Integrantes**
- Luis Bustos
- Antonio Garay
- Nicolás Martín
- Jhon Rodríguez

---

## 1. Descripción del dataset

Se reutiliza el dataset de Spotify de la Práctica 1, **`track_metadata.csv`** (1 200 registros, ~75 KB).
Cada fila tiene 7 columnas separadas por comas (finales de línea `\r\n`):

| Columna        | Descripción                                     | Ejemplo            |
|----------------|-------------------------------------------------|--------------------|
| `track_id`     | Identificador único de la canción               | `track_0001`       |
| `track_title`  | Título                                          | `Hit Song 1`       |
| `artist_name`  | Artista                                         | `Artist 164`       |
| `genre`        | Género musical                                  | `Hip-Hop`          |
| `release_date` | Fecha de lanzamiento (AAAA-MM-DD)               | `2026-06-26`       |
| `is_explicit`  | 1 si tiene contenido explícito, 0 si no         | `1`                |
| `duration_ms`  | Duración en milisegundos                        | `219088`           |

Para comprobar el comportamiento con archivos grandes se incluye `generar_dataset.c`, que produce un CSV con el
mismo formato y el número de filas que se quiera (`make dataset` genera `dataset_grande.csv` con 1 000 000 de
filas, unos 70 MB).

**Criterios de búsqueda** (definidos para este dataset):

| Opción del menú | Mensaje del protocolo     | Regla                                                       |
|-----------------|---------------------------|-------------------------------------------------------------|
| 1. Artista      | `BUSCAR ARTISTA <texto>`  | El artista **contiene** el texto (sin distinguir mayúsculas) |
| 2. Género       | `BUSCAR GENERO <texto>`   | El género **contiene** el texto (sin distinguir mayúsculas)  |
| 3. ID           | `BUSCAR ID <texto>`       | El `track_id` es **exactamente** el texto                    |

---

## 2. Archivos

| Archivo              | Contenido                                                                 |
|----------------------|---------------------------------------------------------------------------|
| `common.h`           | Constantes, palabras del protocolo y prototipos compartidos               |
| `protocolo.c`        | `enviar_todo`, `enviar_linea`, `recibir_linea` (manejo del flujo TCP)      |
| `servidor.c`         | Servidor concurrente: hilo principal con `accept()` + un hilo por cliente |
| `cliente.c`          | Cliente con menú de consola                                               |
| `generar_dataset.c`  | Generador de CSV grandes                                                  |
| `Makefile`           | Compilación de todos los ejecutables                                      |
| `track_metadata.csv` | Dataset                                                                   |
| `DOCUMENTACION.md`   | Explicación detallada del código y guía de estudio                       |

---

## 3. Compilación y ejecución

### Compilación
```bash
make            # compila servidor, cliente y generar_dataset
make dataset    # (opcional) genera dataset_grande.csv con 1 000 000 de filas
make clean      # borra ejecutables y .o
```
El servidor se compila y enlaza con `-pthread`. Cliente y servidor son ejecutables separados.

### Servidor (computador B)
```bash
./servidor [puerto] [archivo_csv] [segundos_inactividad]
./servidor                                   # puerto 5000, track_metadata.csv, sin límite de inactividad
./servidor 5000 dataset_grande.csv 120       # dataset grande y cierre tras 120 s sin solicitudes
```
Al arrancar, el servidor imprime las IPs de sus interfaces y el comando exacto que debe usar el cliente.

### Cliente (computador A)
```bash
./cliente <IP_o_nombre_del_servidor> <puerto>
./cliente 192.168.1.50 5000
./cliente                                    # sin argumentos: pide IP y puerto por teclado
```

### Dirección y puerto utilizados
- **Puerto:** `5000/TCP` (por defecto).
- **IP del servidor:** `________________` *(anotar la IP del equipo servidor el día de la prueba; se obtiene con `ip -4 addr` o del mensaje que imprime el servidor al arrancar).*
- Si el servidor tiene firewall: `sudo ufw allow 5000/tcp`.
- Comprobación de conectividad desde el cliente: `ping <IP>` y `nc -zv <IP> 5000`.

---

## 4. Protocolo de comunicación

Protocolo de **texto**, un mensaje por línea terminada en `\n` (se acepta también `\r\n`). Longitud máxima de
línea: 1024 bytes (`MAX_LINEA_PROTOCOLO`).

**Cliente → Servidor**

| Mensaje                     | Significado                         |
|-----------------------------|-------------------------------------|
| `BUSCAR ARTISTA <texto>`    | Consulta por artista                |
| `BUSCAR GENERO <texto>`     | Consulta por género                 |
| `BUSCAR ID <texto>`         | Consulta por ID exacto              |
| `SALIR`                     | Orden de terminación                |

**Servidor → Cliente**

| Mensaje                         | Significado                                                        |
|---------------------------------|--------------------------------------------------------------------|
| `BIENVENIDO <id> <texto>`       | Saludo al aceptar la conexión                                      |
| `REG id\|titulo\|artista\|genero\|fecha\|explicito\|duracion` | Un registro encontrado  |
| `FIN <enviados> <total>`        | Fin de la respuesta (se envían como máximo 25 registros)          |
| `NADA`                          | La consulta no tuvo resultados                                    |
| `ERR <texto>`                   | Solicitud inválida; la conexión continúa                          |
| `ADIOS <motivo>`                | El servidor cierra la conexión (tras `SALIR`, por inactividad o por mensaje demasiado largo) |

Ejemplo de sesión:
```
S: BIENVENIDO 1 Servidor de consultas Spotify listo
C: BUSCAR ID track_0007
S: REG track_0007|Hit Song 7|Artist 58|Pop|2020-12-29|0|243981
S: FIN 1 1
C: BUSCAR GENERO jazz
S: NADA
C: SALIR
S: ADIOS Hasta luego
```

**TCP como flujo de bytes:** ninguna de las dos partes asume que un `send()` corresponde a un `recv()`.
`enviar_todo()` repite `send()` hasta enviar todos los bytes y `recibir_linea()` acumula lo recibido en un buffer
por conexión hasta encontrar `\n`, conservando los bytes sobrantes para el siguiente mensaje. Con la variable de
entorno `DEPURAR=1` se imprime el tamaño de cada `recv()`.

---

## 5. Estrategia de creación y finalización de hilos

- El **hilo principal** crea el socket de escucha (`socket` → `setsockopt(SO_REUSEADDR)` → `bind` → `listen`) y
  ejecuta `accept()` en un ciclo.
- Por cada conexión aceptada reserva con `malloc` una estructura `InfoCliente` (descriptor, id, IP, puerto), crea
  un hilo con `pthread_create()` pasándole ese puntero e inmediatamente llama a `pthread_detach()`, y vuelve a
  `accept()`.
- Cada **hilo de atención** atiende solo a su cliente hasta que termina la conexión; al salir, siempre:
  `close()` del socket del cliente, decrementa el contador de clientes activos y hace `free()` de `InfoCliente`.
  Al ser hilos *detached*, el sistema libera sus recursos automáticamente al terminar (no hace falta `pthread_join`).
- **Recursos compartidos:** solo los contadores de estadísticas (`clientes_activos`, `clientes_totales`,
  `consultas_totales`), protegidos con `pthread_mutex_t`. El dataset no se comparte abierto: cada consulta abre su
  propio `FILE*`.
- Los hilos se crean con `SIGINT`/`SIGTERM` bloqueadas (`pthread_sigmask`) para que Ctrl+C siempre lo reciba el
  hilo principal, interrumpa `accept()` (EINTR) y el servidor termine de forma ordenada cerrando el socket de escucha.

---

## 6. Manejo de desconexiones y errores

| Situación                                          | Cómo se detecta en el servidor                       | Acción                                           |
|----------------------------------------------------|------------------------------------------------------|--------------------------------------------------|
| Desconexión normal (opción 4 del menú)             | Llega la línea `SALIR`                               | Responde `ADIOS`, cierra socket, termina el hilo |
| Desconexión remota (Ctrl+C / `kill -9` del cliente)| `recv()` devuelve 0 (el kernel del cliente envía FIN)| Cierra socket, termina el hilo                   |
| Conexión abortada (RST)                            | `recv()` = -1, `errno = ECONNRESET`                  | Cierra socket, termina el hilo                   |
| Pérdida de red / equipo apagado                    | Keepalive TCP (30 s + 3 sondas de 5 s): `recv()` = -1, `ETIMEDOUT` | Cierra socket, termina el hilo     |
| Cliente inactivo (si se configuró el límite)       | `SO_RCVTIMEO`: `recv()` = -1, `EAGAIN`               | Envía `ADIOS`, cierra socket, termina el hilo    |
| Escritura a un cliente que ya no está              | `send()` = -1, `EPIPE`/`ECONNRESET` (`SIGPIPE` ignorada + `MSG_NOSIGNAL`) | Cierra socket, termina el hilo |
| Mensaje sin `\n` de más de 1024 bytes              | `recibir_linea()` devuelve `LINEA_LARGA`             | Envía `ADIOS`, cierra socket                     |
| Comando o criterio desconocido                     | Comparación del texto                                | Envía `ERR`, la conexión continúa                |
| Error en `accept()`                                | `accept()` = -1                                      | Se informa y se sigue aceptando                  |

En ningún caso la desconexión de un cliente termina el servidor ni afecta a los demás clientes.
En el cliente se comprueban los errores de `getaddrinfo`, `socket`, `connect` (p. ej. `ECONNREFUSED`), `send`,
`recv` (servidor caído: `recv() == 0`) y `close`.

**Memoria:** el CSV nunca se carga completo; se lee una línea a la vez con `getline()` (buffer dinámico liberado
con `free()` al final de cada consulta). Se verificó con AddressSanitizer/LeakSanitizer (sin fugas) y con
ThreadSanitizer (sin condiciones de carrera) atendiendo consultas simultáneas.

---

## 7. Observaciones con herramientas de Linux

Entorno de las observaciones: Ubuntu sobre WSL2 (kernel 6.18), servidor y dos clientes en la misma máquina
(interfaz `lo`). **Para la sustentación deben repetirse con cliente y servidor en dos computadores distintos.**

### Observación 1: hilos del servidor y en qué llamada están bloqueados (`ps -L`, `pstree`, `/proc`)

Servidor con dos clientes conectados que no envían nada:
```
$ ps -L -o pid,ppid,lwp,nlwp,stat,wchan:22,cmd -p 438
    PID    PPID     LWP NLWP STAT WCHAN                  CMD
    438     437     438    3 Sl+  inet_csk_accept        ./servidor 5000 track_metadata.csv
    438     437     444    3 Sl+  wait_woken             ./servidor 5000 track_metadata.csv
    438     437     445    3 Sl+  wait_woken             ./servidor 5000 track_metadata.csv

$ pstree -p -t 438
servidor(438)-+-{servidor}(444)
              `-{servidor}(445)

$ for t in /proc/438/task/*; do ...; done        # wchan y estado de cada hilo
438: inet_csk_accept  (State: S (sleeping))
444: wait_woken  (State: S (sleeping))
445: wait_woken  (State: S (sleeping))
```
- Un solo proceso (PID 438) con `NLWP = 3`: el hilo principal (LWP = PID) y un hilo por cliente. Los TID 444 y
  445 coinciden con los que imprime el servidor en su registro (`[TID 444]`).
- El hilo principal duerme en `inet_csk_accept`: es el `accept()` bloqueado esperando una conexión.
- Los hilos de atención duermen en `wait_woken`: es el `recv()` bloqueado esperando datos de su cliente.
- `STAT = S` (sueño interrumpible): ninguno consume CPU mientras espera; no hay espera activa.
- En contraste, con tres consultas simultáneas sobre el dataset de 1 000 000 de filas, los tres hilos de atención
  aparecen en estado `R` (~94 % de CPU cada uno) mientras el principal sigue en `inet_csk_accept`: las búsquedas se
  ejecutan en paralelo.

### Observación 2: sockets como descriptores de archivo (`/proc/<pid>/fd`, `ss`, `lsof`)

```
$ ls -l /proc/438/fd
0 -> /dev/null
1 -> /home/.../obs.log
2 -> /home/.../obs.log
3 -> socket:[19411]        <- socket de escucha
4 -> socket:[19413]        <- cliente #1
5 -> socket:[19417]        <- cliente #2

$ ss -tanp | grep 5000
LISTEN 0 16   0.0.0.0:5000     0.0.0.0:*       users:(("servidor",pid=438,fd=3))
ESTAB  0 0  127.0.0.1:36228  127.0.0.1:5000    users:(("cliente",pid=441,fd=3))
ESTAB  0 0  127.0.0.1:36242  127.0.0.1:5000    users:(("cliente",pid=442,fd=3))
ESTAB  0 0  127.0.0.1:5000   127.0.0.1:36242   users:(("servidor",pid=438,fd=5))
ESTAB  0 0  127.0.0.1:5000   127.0.0.1:36228   users:(("servidor",pid=438,fd=4))

$ lsof -nP -a -i -p 441
cliente 441 ... 3u IPv4 21424 0t0 TCP 127.0.0.1:36228->127.0.0.1:5000 (ESTABLISHED)
```
- Cada socket es un descriptor más en la tabla del proceso (`socket:[inodo]`), igual que un archivo.
- El socket de escucha (fd 3, estado `LISTEN`, cola de 16 = `BACKLOG`) es distinto de los sockets conectados
  devueltos por `accept()` (fd 4 y 5, estado `ESTAB`), uno por cliente.
- Cada conexión se identifica por la 4-tupla (IP y puerto local, IP y puerto remoto); los clientes usan puertos
  efímeros (36228, 36242) asignados por el kernel en `connect()`.
- El CSV no aparece abierto: solo se abre durante una consulta.

Después de que el cliente 1 salió con `SALIR` y el cliente 2 fue terminado con `kill -9`:
```
LISTEN    0 0   0.0.0.0:5000     0.0.0.0:*
TIME-WAIT 0 0 127.0.0.1:36242  127.0.0.1:5000
TIME-WAIT 0 0 127.0.0.1:5000   127.0.0.1:36228
```
y el registro del servidor muestra:
```
[cliente #1 ...][TID 444] Conexión finalizada. Motivo: desconexión normal (orden SALIR). Clientes activos: 1
[cliente #2 ...][TID 445] Conexión finalizada. Motivo: desconexión remota (recv() devolvió 0). Clientes activos: 0
```
- `kill -9` del cliente: el kernel del cliente cierra su socket y envía FIN, por eso el servidor ve `recv() == 0`.
- `TIME-WAIT` queda del lado que cerró primero (el cliente 2 al morir; el servidor tras `ADIOS` al cliente 1).
  Por esto el servidor usa `SO_REUSEADDR`, para poder reiniciarse sin error `Address already in use`.

### Observación 3: datos en disco vs. memoria residente (`/proc/<pid>/status`, `ls -lh`)

```
$ ls -lh dataset_grande.csv
-rw-r--r-- 1 ... 70M dataset_grande.csv
$ grep VmRSS /proc/<pid>/status          # servidor en reposo
VmRSS:      2092 kB
$ grep VmRSS /proc/<pid>/status          # durante 3 búsquedas simultáneas sobre 1 000 000 filas
VmRSS:      2216 kB
```
El archivo ocupa 70 MB en disco y el servidor usa ~2 MB de memoria residente incluso recorriéndolo con tres hilos:
solo hay en memoria una línea por consulta.

### Observación 4: recv() no corresponde con send() (`DEPURAR=1`)

Un cliente envió `"BUSCAR "`, `"ID trac"` y `"k_0005\nSALIR\n"` en tres `send()` separados:
```
[DEPURAR] recv() en fd 4 devolvió 7 bytes
[DEPURAR] recv() en fd 4 devolvió 7 bytes
[DEPURAR] recv() en fd 4 devolvió 13 bytes
[SERVIDOR][cliente #1 ...] Solicitud recibida: "BUSCAR ID track_0005"
[SERVIDOR][cliente #1 ...] Solicitud recibida: "SALIR"
```
Un mensaje llegó en tres fragmentos y el último `recv()` trajo el final de un mensaje y otro mensaje completo; el
buffer de `recibir_linea()` los reconstruye correctamente.

### Observación 5: llamadas al sistema (`strace`) — *completar en el laboratorio*

```bash
strace -f -e trace=socket,setsockopt,bind,listen,accept,accept4,clone,clone3,sendto,recvfrom,openat,close ./servidor
strace -e trace=socket,connect,sendto,recvfrom,close ./cliente <IP> 5000
```
*(Pegar aquí la secuencia obtenida y comentar: `accept` sin resultado mientras espera, el `clone3` de cada
`pthread_create`, los `recvfrom` del hilo, el `openat`/`close` del CSV por consulta y el `close` del socket.)*

---

## 8. Uso de herramientas de IA

Se utilizó un asistente de IA (Claude) como apoyo para estructurar el código, redactar comentarios y
documentación, y sugerir casos de prueba (consultas simultáneas, fragmentación de mensajes, desconexiones con
`kill -9` y RST, ejecución con AddressSanitizer/ThreadSanitizer). Todo el código fue revisado, ejecutado y
comprendido por los integrantes del grupo.
