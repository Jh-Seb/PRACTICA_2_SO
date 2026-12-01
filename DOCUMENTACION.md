# Documentación completa — Práctica 2 (Sockets, hilos y cliente-servidor)

> Este documento está escrito para alguien que **sabe programar en Python pero no en C**. Explica el código de
> la práctica, los conceptos de sistemas operativos que hay detrás y todo lo necesario para la sustentación.
> El `README.md` (el LEEME que pide el enunciado) es el entregable formal; este documento es tu material de estudio.

---

## Índice

1. [La práctica en 2 minutos](#1-la-práctica-en-2-minutos)
2. [Cómo compilar, ejecutar y probar](#2-cómo-compilar-ejecutar-y-probar)
3. [C para quien viene de Python](#3-c-para-quien-viene-de-python)
4. [Conceptos de sistemas operativos que necesitas](#4-conceptos-de-sistemas-operativos-que-necesitas)
5. [Arquitectura del proyecto](#5-arquitectura-del-proyecto)
6. [El protocolo de comunicación en detalle](#6-el-protocolo-de-comunicación-en-detalle)
7. [Recorrido del código, archivo por archivo](#7-recorrido-del-código-archivo-por-archivo)
8. [Hilos en profundidad](#8-hilos-en-profundidad)
9. [Desconexiones y errores](#9-desconexiones-y-errores)
10. [Dataset y memoria](#10-dataset-y-memoria)
11. [Herramientas de observación de Linux](#11-herramientas-de-observación-de-linux)
12. [Guía de sustentación](#12-guía-de-sustentación)
13. [Problemas frecuentes](#13-problemas-frecuentes)
14. [Glosario](#14-glosario)

---

## 1. La práctica en 2 minutos

Hay **dos programas** que corren en **dos computadores distintos** y se hablan por la red usando **TCP**:

```
 Computador A                                      Computador B
┌──────────────────┐        red IP (TCP)        ┌─────────────────────────────────────┐
│  ./cliente       │ ─────────────────────────► │  ./servidor                          │
│  menú de consola │ ◄───────────────────────── │   hilo principal: accept() en ciclo  │
└──────────────────┘   "BUSCAR ID track_0001"   │   hilo cliente 1 ─┐                  │
                       "REG track_0001|...|..." │   hilo cliente 2 ─┼─► lee el CSV     │
                       "FIN 1 1"                │   hilo cliente n ─┘   línea a línea  │
                                                └─────────────────────────────────────┘
```

- El **cliente** muestra un menú (buscar por artista, por género, por ID, salir), manda la consulta como una
  línea de texto y muestra lo que el servidor responde.
- El **servidor** espera conexiones. Cada vez que llega un cliente, crea un **hilo** dedicado solo a ese cliente
  y vuelve a esperar más clientes. El hilo atiende consultas leyendo el CSV **desde el disco**, línea por línea,
  hasta que el cliente se va.
- Es la continuación de la Práctica 1: el mismo dataset y las mismas consultas, pero en vez de FIFO o memoria
  compartida (que solo sirven **dentro de una misma máquina**) se usan **sockets** (que sirven **entre máquinas**),
  y en vez de un servidor que atiende a un cliente a la vez, uno **concurrente** con hilos.

### Mapa: requisito del enunciado → dónde se cumple

| Requisito del PDF                                              | Dónde / cómo                                                        |
|----------------------------------------------------------------|---------------------------------------------------------------------|
| ≥ 2 criterios de búsqueda                                       | ARTISTA, GENERO, ID (`servidor.c: fila_coincide`)                   |
| Conexión TCP cliente-servidor                                   | `cliente.c: conectar_servidor`, `servidor.c: crear_socket_escucha`  |
| Cliente recibe IP/nombre y puerto por argumentos o teclado      | `cliente.c: main` (usa `getaddrinfo`, acepta nombres)               |
| Mostrar registros / informar cuando no hay resultados           | `cliente.c: recibir_respuesta` (`REG`, `FIN`, `NADA`)               |
| Varias consultas en la misma conexión                           | ciclo `while (conexion_viva)` del cliente y `while (continuar)` del hilo |
| Fin controlado desde el cliente                                 | opción 4 → `SALIR` → `ADIOS` → `close`                              |
| Protocolo que distingue consulta, parámetros, respuesta, fin    | Sección 6 / `common.h`                                              |
| TCP es flujo de bytes (send ≠ recv)                             | `protocolo.c: enviar_todo`, `recibir_linea`                         |
| Comprobar retornos                                              | Todas las llamadas (`< 0` → `perror`/`strerror`)                    |
| Errores de red no tumban el servidor                            | `SIGPIPE` ignorada, `MSG_NOSIGNAL`, `continue` en `accept`         |
| `pthread_create` por cliente, principal sigue en `accept`       | `servidor.c: main`, ciclo de aceptación                              |
| Liberar hilos con join/detach                                   | `pthread_detach` justo después de `pthread_create`                  |
| Cerrar socket del cliente al terminar                           | final de `atender_cliente`                                          |
| Desconexión normal / remota / inesperada                        | `atender_cliente` (SALIR / `LINEA_CERRADA` / `LINEA_ERROR`)         |
| CSV en disco, no cargado completo                               | `procesar_busqueda` con `getline`                                    |
| Recursos compartidos modificables protegidos                    | `mutex_estadisticas`                                                |
| Memoria dinámica liberada                                       | `InfoCliente` (malloc/free), buffer de `getline`, `getaddrinfo`, `getifaddrs` |
| Archivos grandes                                                | `generar_dataset.c`, `make dataset`                                  |
| gcc + Makefile, ejecutables separados, servidor con pthreads    | `Makefile` (`-pthread`)                                              |
| LEEME con todo lo pedido                                        | `README.md`                                                          |

---

## 2. Cómo compilar, ejecutar y probar

### 2.1 Requisitos

Un Linux (Ubuntu del laboratorio, una VM, o WSL para pruebas en tu propio equipo) con:

```bash
sudo apt install build-essential        # gcc y make
sudo apt install strace lsof net-tools  # herramientas de observación (strace no viene instalado por defecto)
```

### 2.2 Compilar

```bash
cd PRACTICA2
make
```

`make` lee el `Makefile` y ejecuta estas órdenes (lo verás en pantalla):

```
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -pthread -c servidor.c -o servidor.o
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -pthread -c protocolo.c -o protocolo.o
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -pthread -o servidor servidor.o protocolo.o
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -c cliente.c -o cliente.o
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -o cliente cliente.o protocolo.o
gcc -Wall -Wextra -std=c11 -D_GNU_SOURCE -g -o generar_dataset generar_dataset.c
```

- `-c archivo.c -o archivo.o`: **compila** un `.c` a código máquina, pero todavía no es un programa ejecutable
  (es un "objeto", con funciones sueltas).
- La línea sin `-c` **enlaza** (linking): junta varios `.o` y las bibliotecas en un ejecutable.
  `protocolo.o` se enlaza tanto en el servidor como en el cliente: así ambos comparten las mismas funciones de red.
- `-pthread`: le dice a gcc que el programa usa hilos POSIX (define macros necesarias y enlaza la biblioteca de
  hilos). El enunciado exige que el servidor se enlace con soporte de hilos: es esto.
- `-Wall -Wextra`: activa advertencias. El código compila **sin ninguna advertencia**.

### 2.3 Probar en una sola máquina (para practicar)

Terminal 1:
```bash
./servidor
```
Terminal 2 y 3 (dos clientes a la vez):
```bash
./cliente 127.0.0.1 5000
```

### 2.4 Ejecutar en dos computadores (lo que pide el enunciado)

Esta es la guía completa, paso a paso, para la demostración real: un **PC servidor** y un **PC cliente**,
cada uno con su propio Linux (nativo, máquina virtual o WSL).

```
      PC CLIENTE                         misma red Wi-Fi / LAN                     PC SERVIDOR
┌──────────────────────┐                (192.168.10.x)                   ┌───────────────────────────┐
│ ./cliente IP 5000    │ ─────────── TCP, puerto 5000 ─────────────────► │ ./servidor 5000           │
│ (puerto efímero, ej. │ ◄────────────────────────────────────────────── │ escucha en 0.0.0.0:5000   │
│  192.168.10.25:51234)│                                                 │ IP: 192.168.10.18         │
└──────────────────────┘                                                 └───────────────────────────┘
```

> **Regla de oro:** los **dos PCs tienen que estar en la misma red** (el mismo Wi-Fi o el mismo switch). Si
> uno está en el Wi-Fi de la casa y el otro en datos móviles o en otra red, **no funciona**, aunque todo lo demás
> esté perfecto. Revisa esto antes que cualquier otra cosa.

#### Paso 0 — En los DOS PCs: tener el código compilado

```bash
sudo apt update
sudo apt install build-essential git netcat-openbsd    # gcc, make, git y nc
git clone https://github.com/Jh-Seb/PRACTICA_2_SO.git
cd PRACTICA_2_SO
make
```

Debe terminar sin errores y crear `servidor`, `cliente` y `generar_dataset`. Si ya tienes la carpeta, basta con
`cd` a ella y `make`.

---

#### PC SERVIDOR

**S1. Averiguar la IP del servidor.**

- **Linux nativo o máquina virtual en modo *bridge*:**
  ```bash
  ip -4 addr
  ```
  Busca la interfaz de red real (`enp…`, `eth…` o `wl…`) y su línea `inet`, por ejemplo
  `inet 192.168.10.18/24`. La IP es `192.168.10.18`. **No** sirven `127.0.0.1` (es "yo mismo") ni
  `10.255.255.254`.

- **WSL2 en Windows:** sigue primero los pasos **S1-WSL**, más abajo. Por defecto WSL está detrás de un NAT y su
  IP `172.x.x.x` **no es alcanzable** desde otro PC.

**S2. Abrir el puerto en el firewall de Linux** (solo si `ufw` está activo):

```bash
sudo ufw status            # si dice "inactive", sáltate este paso
sudo ufw allow 5000/tcp
```

**S3. Arrancar el servidor:**

```bash
./servidor 5000
```

Al arrancar, el servidor imprime las direcciones por las que se le puede llamar:

```
[SERVIDOR] Direcciones para conectarse desde un cliente:
           lo       -> ./cliente 127.0.0.1 5000
           eth0     -> ./cliente 192.168.10.18 5000      <- ESTA es la que le das al cliente
```

Deja esta terminal abierta: ahí verás los mensajes de cada cliente (conexión, consultas, desconexión).

**S4. Comprobar que está escuchando** (en otra terminal del mismo PC):

```bash
ss -ltnp | grep 5000
```

Debe aparecer `LISTEN ... 0.0.0.0:5000 ... users:(("servidor",pid=...))`. `0.0.0.0` significa que acepta
conexiones por cualquier interfaz, incluida la de la red.

---

#### S1-WSL — Solo si el servidor corre en WSL2 (Windows)

Esto se hace **una sola vez** en el PC servidor. Los comandos son de **PowerShell de Windows**, no de Linux.

**a) Activar el modo de red "espejo"**, para que WSL use la misma IP que Windows en la red. En PowerShell normal:

```powershell
Set-Content -Path "$env:USERPROFILE\.wslconfig" -Value "[wsl2]`r`nnetworkingMode=mirrored" -Encoding ascii
```

```powershell
wsl --shutdown
```

(Si ya tenías un `.wslconfig` con otras opciones, ábrelo con el Bloc de notas y agrega solo la línea
`networkingMode=mirrored` debajo de `[wsl2]`, sin borrar el resto.)

**b) Abrir el puerto 5000** en los **dos** firewalls: el de Windows y el de Hyper-V, que protege a WSL. Abre
PowerShell **como administrador** (clic derecho → "Ejecutar como administrador"):

```powershell
New-NetFirewallRule -DisplayName "Practica2 5000" -Direction Inbound -Protocol TCP -LocalPort 5000 -Action Allow
```

```powershell
New-NetFirewallHyperVRule -Name "Practica2" -DisplayName "Practica2 5000" -Direction Inbound -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 5000
```

`{40E0AC32-…}` es el identificador fijo que Windows usa para WSL. Las dos órdenes deben responder con
`Enabled : True` y `Action : Allow`.

**c) Verificar.** Abre WSL de nuevo y ejecuta:

```bash
ip -4 addr
```

Ahora `eth0` debe mostrar la **misma IP que Windows** (por ejemplo `192.168.10.18/24`), ya no `172.x.x.x`. Para
confirmarla desde Windows, ejecuta `ipconfig` y busca "Dirección IPv4" en el adaptador **Wi-Fi** o **Ethernet**.
No sirve la de `vEthernet (WSL)`; ese adaptador incluso desaparece en modo espejo.

Si sigue saliendo `172.x.x.x`, actualiza WSL y repite:

```powershell
wsl --update
```

```powershell
wsl --shutdown
```

Después continúa con **S2** y **S3**.

> En modo espejo, un `Test-NetConnection 192.168.10.18 -Port 5000` hecho **desde el mismo Windows** falla
> aunque todo esté bien, porque Windows no se alcanza a sí mismo hacia WSL por la IP de red. Esa prueba no
> cuenta: la que vale es la del otro PC (paso C3).

---

#### PC CLIENTE

**C1. Verificar que está en la misma red que el servidor.**

```bash
ip -4 addr          # en Linux / WSL
```

```powershell
ipconfig            # en Windows (si el cliente usa WSL, mira la IP de Windows, no la 172.x de WSL)
```

Las dos IPs deben compartir el prefijo. Por ejemplo, servidor `192.168.10.18` y cliente `192.168.10.25`, ambos
con máscara `/24` (`255.255.255.0`). Si el cliente tiene `192.168.1.x` o `10.x.x.x`, **están en redes
distintas**: conéctalo al mismo Wi-Fi.

> El cliente **no** necesita modo espejo ni reglas de firewall: solo hace conexiones *salientes*, y esas pasan
> sin problema por el NAT de WSL.

**C2. (Opcional) Probar que el equipo responde:**

```bash
ping -c 3 192.168.10.18
```

Si no responde **no es concluyente**: Windows bloquea el `ping` por defecto. La prueba de verdad es la siguiente.

**C3. Probar el puerto con `nc`** (la prueba definitiva de red):

```bash
nc -v 192.168.10.18 5000
```

Lo que puedes ver y qué significa:

| Resultado | Significado | Qué hacer |
|---|---|---|
| `Connection to 192.168.10.18 5000 port [tcp/*] succeeded!` y luego `BIENVENIDO 1 Servidor de consultas Spotify listo` | ✅ La red funciona | Escribe `SALIR` y pasa a C4 |
| `Connection refused` (inmediato) | El paquete **sí llegó** al PC, pero nadie escucha en el 5000 | El servidor no está corriendo, o usa otro puerto |
| Se queda "pensando" y luego `Connection timed out` | El paquete **nunca recibió respuesta** | 1) PCs en redes distintas; 2) firewall; 3) el router aísla los equipos |
| `No route to host` | No hay camino hasta esa IP | IP mal escrita o redes distintas |

**C4. Ejecutar el cliente:**

```bash
./cliente 192.168.10.18 5000
```

O solo `./cliente`, y el programa pide la IP y el puerto por teclado. Al conectar, el cliente muestra los dos
extremos de la conexión:

```
[CLIENTE] Conexión TCP establecida (fd=3): 192.168.10.25:51234  ->  192.168.10.18:5000
```

A la izquierda está el cliente, con el **puerto efímero** que le asignó el sistema operativo (`51234`). A la
derecha está el servidor.

**C5. Hacer consultas desde el menú:**

```
  1. Buscar canciones por artista        -> escribe, por ejemplo: Artist 164
  2. Buscar canciones por género         -> escribe, por ejemplo: Pop
  3. Buscar canción por ID (track_id)    -> escribe, por ejemplo: track_0001
  4. Salir (cerrar la conexión)
```

Haz **varias consultas en la misma conexión** (lo pide el enunciado) y termina con **4) Salir**. El cliente
envía `SALIR`, el servidor responde `ADIOS` y ambos cierran el socket.

---

#### Pasos para la demostración (con los dos PCs ya conectados)

**D1. Concurrencia:** abre **dos o tres terminales en el PC cliente** y ejecuta `./cliente 192.168.10.18 5000` en
cada una. Si otro compañero tiene el código, también puede conectarse desde su PC. En la terminal del servidor
verás líneas como `[SERVIDOR][cliente #2 192.168.10.25:51240][TID 1234] ...`: cada cliente tiene su número,
su IP y puerto, y un **TID distinto**, porque lo atiende un hilo diferente.

**D2. Evidencia en el PC servidor**, mientras los clientes están conectados:

```bash
PID=$(pgrep -x servidor)
ps -L -o pid,tid,stat,wchan:20,comm -p $PID   # un hilo por cliente + el principal
ss -tnp | grep 5000                           # conexiones ESTABLISHED con la IP REAL del cliente remoto
ls -l /proc/$PID/fd                           # descriptores: socket de escucha + un socket por cliente
lsof -p $PID -a -i                            # lo mismo, con IP:puerto de cada extremo
```

En `ss` y `lsof` debe aparecer la IP del otro PC (`192.168.10.25:51234`), no `127.0.0.1`. **Esa es la prueba de
que la comunicación es entre dos máquinas distintas.** Guarda estas salidas para el `README.md`.

**D3. Desconexión inesperada:** en una de las terminales del cliente presiona `Ctrl+C`, o cierra la ventana. El
servidor debe registrar la desconexión de **ese** cliente y seguir atendiendo a los demás.

**D4. Apagar el servidor:** `Ctrl+C` en su terminal. Cierra el socket de escucha e imprime las estadísticas.

---

#### Si no conecta: lista de chequeo en orden

1. ¿Los dos PCs están en la **misma red**? Compara las IPs (C1). Es la causa número uno.
2. ¿El servidor está corriendo y escuchando en `0.0.0.0:5000`? (S4)
3. ¿Estás usando la **IP correcta**? La de la red (`192.168…`), no `127.0.0.1`, ni `172.x` de WSL, ni la de
   `vEthernet`.
4. Si el servidor está en **WSL**: ¿`ip -4 addr` muestra la IP de Windows (modo espejo activo) y creaste
   **las dos** reglas de firewall? (S1-WSL)
5. Si todo lo anterior está bien y sigue el `timed out`, el **router aísla los dispositivos** ("AP isolation"),
   algo típico en redes de universidades, hoteles o de invitados. Solución: conecta **los dos PCs al hotspot de
   un celular**, vuelve a mirar la IP del servidor (cambiará) y repite desde C3.

> **La IP cambia según la red.** La IP que funcionó en tu casa no será la del laboratorio. El día de la
> sustentación, vuelve a ejecutar `ip -4 addr` en el servidor y usa esa (y es la que va en el `README.md`).

#### Limpieza (opcional, en el PC servidor con WSL, cuando ya no lo necesites)

En PowerShell como administrador:

```powershell
Remove-NetFirewallRule -DisplayName "Practica2 5000"
```

```powershell
Remove-NetFirewallHyperVRule -Name "Practica2"
```

Para volver al modo NAT normal, borra la línea `networkingMode=mirrored` de `%UserProfile%\.wslconfig` y ejecuta
`wsl --shutdown`.

### 2.5 Dataset grande

```bash
make dataset                        # 1 000 000 de filas (~70 MB) en dataset_grande.csv
make dataset FILAS=5000000          # o el número que quieras
./servidor 5000 dataset_grande.csv
```
En el dataset grande los IDs tienen 7 dígitos: `track_0000001`.

### 2.6 Probar el protocolo "a mano" con `nc`

Como el protocolo es texto, puedes hablar con el servidor sin el cliente, usando `nc` (netcat):

```bash
nc 127.0.0.1 5000
BIENVENIDO 1 Servidor de consultas Spotify listo     <- lo escribe el servidor
BUSCAR ID track_0001                                 <- lo escribes tú
REG track_0001|Hit Song 1|Artist 164|Hip-Hop|2026-06-26|1|219088
FIN 1 1
SALIR
ADIOS Hasta luego
```
Esto es muy útil en la sustentación para mostrar el protocolo "desnudo".

### 2.7 Opciones extra del servidor

```bash
./servidor 5000 track_metadata.csv 30     # cierra a los clientes que pasen 30 s sin enviar nada
DEPURAR=1 ./servidor                      # imprime cuántos bytes devuelve cada recv()
```

---

## 3. C para quien viene de Python

Esta sección explica **solo lo que aparece en el código**, comparándolo con Python.

### 3.1 Compilado vs. interpretado

| Python                                     | C                                                               |
|--------------------------------------------|-----------------------------------------------------------------|
| `python servidor.py` lee y ejecuta el texto | Primero `gcc` traduce el texto a código máquina (un ejecutable) |
| Los errores de tipo aparecen al ejecutar    | Muchos errores aparecen al compilar                             |
| Si cambias el `.py`, ya está                | Si cambias el `.c`, **hay que volver a compilar** (`make`)      |
| `pip` / `requirements.txt`                  | `#include` + bibliotecas del sistema + `Makefile`               |

El `Makefile` es como un script de "build": dice qué archivo depende de cuál y qué comando lo genera. `make`
solo recompila lo que cambió (compara fechas de modificación).

### 3.2 `#include`, `#define` y archivos `.h`

```c
#include <stdio.h>     // como "import" de la biblioteca estándar (printf, fopen...)
#include "common.h"    // como "import" de un módulo propio (entre comillas = archivo local)
#define MAX_RESULTADOS 25   // constante: el preprocesador reemplaza el texto antes de compilar
```

- Un `.h` (cabecera) contiene **declaraciones**: "existe una función `enviar_linea` que recibe esto y devuelve
  aquello". Un `.c` contiene la **implementación**. En Python ambas cosas están en el mismo `.py`.
- `#ifndef COMMON_H / #define COMMON_H / ... / #endif` es un *include guard*: evita que el contenido se procese dos
  veces si se incluye dos veces.
- `#define` no es una variable: es "buscar y reemplazar" antes de compilar. `CMD_BUSCAR " %s %s"` se convierte en
  `"BUSCAR" " %s %s"`, y en C dos literales de texto seguidos se pegan: `"BUSCAR %s %s"`.

### 3.3 Tipos

En C cada variable tiene un tipo fijo que se declara:

| C                    | Qué es                                          | Python aproximado |
|----------------------|-------------------------------------------------|-------------------|
| `int`                | entero (normalmente 32 bits)                    | `int` (sin límite en Python) |
| `long`               | entero más grande (64 bits en Linux x86-64)     | `int`             |
| `size_t`             | entero sin signo para tamaños (nunca negativo)  | `int` ≥ 0         |
| `ssize_t`            | como `size_t` pero puede ser -1 (para errores)  | `int`             |
| `char`               | un byte (un carácter ASCII)                     | `bytes` de largo 1 |
| `char buf[1024]`     | arreglo fijo de 1024 bytes                      | `bytearray(1024)` |
| `const char *`       | puntero a texto que no se modificará            | `str`             |
| `void`               | "nada" (función que no devuelve valor)          | `-> None`         |

### 3.4 Cadenas de texto (lo más distinto a Python)

En C **no existe** el tipo `str`. Un texto es un arreglo de `char` que termina en el byte `'\0'` (cero):

```
"SALIR"  en memoria:   'S' 'A' 'L' 'I' 'R' '\0'
```

Consecuencias:
- No hay `len(s)`: `strlen(s)` recorre hasta encontrar el `'\0'`.
- **No se comparan con `==`** (eso compararía direcciones de memoria). Se usa `strcmp(a, b)`, que devuelve **0 si
  son iguales**. Por eso verás `if (strcmp(linea, CMD_SALIR) == 0)`.
- `strncmp(a, b, n)`: compara solo los primeros `n` caracteres ≈ `a.startswith(b)`.
- `snprintf(buf, tam, "FIN %d %ld", a, b)` ≈ `buf = f"FIN {a} {b}"`, pero nunca escribe más de `tam` bytes
  (protege contra desbordamientos).
- `strchr(s, ' ')` ≈ `s.find(' ')`, pero devuelve un **puntero** a la posición (o `NULL` si no está).
- `memchr(buf, '\n', n)`: igual pero sobre bytes que no necesariamente terminan en `'\0'`.
- `memcpy(dst, src, n)` copia `n` bytes; `memmove` hace lo mismo pero funciona aunque origen y destino se solapen.
- Para "cortar" un texto se escribe un `'\0'` en medio: `*espacio = '\0';` parte `"ARTISTA Artist 5"` en
  `"ARTISTA"` y, desde el carácter siguiente, `"Artist 5"`. Esto es lo que hace `.split(' ', 1)` en Python,
  pero sin crear nuevas cadenas.

### 3.5 Punteros

Un puntero es una variable que guarda una **dirección de memoria**. En Python todas las variables son, en el
fondo, referencias; en C lo haces explícito.

```c
int x = 5;
int *p = &x;    // p guarda la dirección de x   (&x = "dirección de x")
*p = 7;         // escribe 7 en lo que apunta p (ahora x vale 7)
```

Dónde aparece en el código:
- **Pasar algo para que la función lo modifique**: `recibir_linea(&lector, linea, sizeof(linea))` pasa la dirección
  de `lector` para que la función actualice su buffer. En Python pasarías el objeto y la función lo mutaría.
- **Parámetros de salida**: `convertir_entero(texto, 1, 65535, &valor)` escribe el resultado en `valor`. En Python
  simplemente harías `return valor`; en C el `return` se usa para el código de error y el dato sale por el puntero.
- **Aritmética de punteros**: en `enviar_todo`, `p += enviados` avanza el puntero `enviados` bytes. Es como
  `datos = datos[enviados:]` en Python, pero sin copiar nada.
- `info->fd` es lo mismo que `(*info).fd`: acceder a un campo de una estructura a través de un puntero.
  Si tienes la estructura directamente (no un puntero) se usa punto: `lector.usados`.
- `NULL` ≈ `None` para punteros.
- `void *` es un "puntero a cualquier cosa" (sin tipo). `pthread_create` pasa el argumento del hilo como `void *`
  y el hilo lo convierte de vuelta: `InfoCliente *info = (InfoCliente *)argumento;`.

### 3.6 `struct`, `typedef` y `enum`

```c
typedef struct {
    int  fd;
    int  id;
    char ip[INET_ADDRSTRLEN];
    int  puerto;
} InfoCliente;
```
≈
```python
@dataclass
class InfoCliente:
    fd: int
    id: int
    ip: str
    puerto: int
```
Una `struct` es un "paquete" de campos sin métodos. `typedef` le da un nombre corto al tipo.

`enum { CAMPO_ID = 0, CAMPO_TITULO, ... }` crea constantes enteras consecutivas (0, 1, 2…) ≈ `IntEnum`.

### 3.7 Memoria: pila (stack) vs. montón (heap)

Python libera la memoria solo (recolector de basura). **C no.**

| Dónde                    | Cómo se crea                      | Cuándo desaparece                         |
|--------------------------|-----------------------------------|-------------------------------------------|
| **Pila** (variables locales) | `char linea[1024];` dentro de una función | Automáticamente al salir de la función |
| **Heap** (memoria dinámica)  | `malloc(tamaño)`                  | **Solo cuando llamas `free(puntero)`**    |

- Si haces `malloc` y nunca `free` → **fuga de memoria** (memory leak).
- Si haces `free` y luego sigues usando el puntero → error grave (*use after free*).
- En el código hay cuatro usos de memoria dinámica, todos liberados:
  1. `InfoCliente` (`malloc` en `main` del servidor, `free` al final del hilo).
  2. El buffer de `getline()` (lo crea/agranda `getline`, `free(linea)` al terminar la consulta).
  3. La lista de `getaddrinfo()` en el cliente (`freeaddrinfo`).
  4. La lista de `getifaddrs()` en el servidor (`freeifaddrs`).
- **Cada hilo tiene su propia pila.** Las variables locales de `atender_cliente` (`lector`, `linea`, `motivo`) son
  privadas de ese hilo.

### 3.8 Errores: no hay excepciones

En C no existen `try/except`. Las funciones del sistema indican error con su **valor de retorno** (casi siempre
`-1` o `NULL`) y dejan el motivo en una variable global por hilo llamada **`errno`**.

```c
int fd = socket(AF_INET, SOCK_STREAM, 0);
if (fd < 0) {                      // ¿falló?
    perror("[SERVIDOR] socket");   // imprime "[SERVIDOR] socket: <texto del errno>"
    return -1;
}
```

- `perror("x")` imprime `x: descripción del error`.
- `strerror(errno)` devuelve el texto del error para usarlo en un `printf`.
- **Excepciones a la regla:** las funciones `pthread_*` **no usan errno**: devuelven directamente el número de
  error (0 = éxito). `getaddrinfo` devuelve su propio código que se traduce con `gai_strerror`.

Equivalencias con las excepciones de Python que ya conoces (Python las genera a partir del mismo `errno`):

| errno en C      | Excepción en Python            | Significado                                  |
|-----------------|--------------------------------|----------------------------------------------|
| `ECONNREFUSED`  | `ConnectionRefusedError`       | Nadie escucha en ese puerto                  |
| `ECONNRESET`    | `ConnectionResetError`         | El otro extremo abortó la conexión (RST)     |
| `EPIPE`         | `BrokenPipeError`              | Escribir en una conexión que el otro cerró   |
| `ETIMEDOUT`     | `TimeoutError`                 | Sin respuesta (connect o keepalive)          |
| `EAGAIN`        | `socket.timeout` / `BlockingIOError` | Venció el tiempo de `SO_RCVTIMEO`      |
| `EADDRINUSE`    | `OSError: [Errno 98] Address already in use` | Puerto ocupado              |
| `EINTR`         | (Python lo reintenta solo)     | Una señal interrumpió la llamada             |

### 3.9 Palabras clave que verás

- `static` en una **variable global** o **función**: "privada de este archivo" (como el `_nombre` en Python, pero de
  verdad). `static` dentro de una función: variable que conserva su valor entre llamadas.
- `const`: "esto no se modifica".
- `volatile sig_atomic_t`: tipo especial para una bandera que un **manejador de señales** escribe y el programa
  lee. Garantiza que la escritura es atómica y que el compilador no "optimice" la lectura.
- `(void)senal;`: "sé que no uso este parámetro" (silencia una advertencia).
- `for (;;)`: ciclo infinito ≈ `while True:`.
- `continue` y `break`: igual que en Python.

### 3.10 Funciones con número variable de argumentos (`...`)

```c
int enviar_linea(int fd, const char *formato, ...)
```
≈ `def enviar_linea(fd, formato, *args)`. Dentro se usan `va_list`, `va_start`, `va_end` para pasarle esos
argumentos a `vsnprintf` (la versión de `snprintf` que recibe la lista). El `__attribute__((format(printf, 2, 3)))`
le pide a gcc que revise que los `%d`, `%s` coincidan con los argumentos, igual que hace con `printf`.

### 3.11 `main(int argc, char *argv[])`

≈ `sys.argv`. `argc` es `len(sys.argv)` y `argv[0]` es el nombre del programa. `./servidor 5000 datos.csv` →
`argc = 3`, `argv[1] = "5000"`, `argv[2] = "datos.csv"`. Los argumentos son texto: el puerto se convierte a número
con `strtol` (≈ `int("5000")`), validando que sea un número completo.

### 3.12 La API de sockets de Python es la misma que la de C

El módulo `socket` de Python es una capa delgada sobre exactamente las mismas llamadas al sistema. Esta tabla es
probablemente lo más útil para ti:

| C (este proyecto)                                         | Python                                               |
|-----------------------------------------------------------|------------------------------------------------------|
| `fd = socket(AF_INET, SOCK_STREAM, 0)`                    | `s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)` |
| `setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &uno, sizeof uno)` | `s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)` |
| `bind(fd, (struct sockaddr*)&dir, sizeof dir)`            | `s.bind(("0.0.0.0", 5000))`                          |
| `listen(fd, 16)`                                          | `s.listen(16)`                                       |
| `nuevo = accept(fd, &dir_cliente, &largo)`                | `conn, addr = s.accept()`                            |
| `getaddrinfo(host, puerto, ...)` + `connect(...)`         | `s.connect((host, puerto))`                          |
| `send(fd, datos, n, MSG_NOSIGNAL)` (en un ciclo)          | `s.sendall(datos)`                                   |
| `recv(fd, buf, n, 0)` → `0` = cerrado                     | `s.recv(n)` → `b''` = cerrado                        |
| `recibir_linea(&lector, ...)`                             | `s.makefile().readline()`                            |
| `close(fd)`                                               | `s.close()`                                          |
| `pthread_create(&hilo, NULL, atender_cliente, info)`      | `threading.Thread(target=atender_cliente, args=(info,)).start()` |
| `pthread_detach(hilo)`                                    | (no hay equivalente exacto; parecido a no hacer nunca `join`) |
| `pthread_join(hilo, NULL)`                                | `t.join()`                                           |
| `pthread_mutex_lock(&m); ...; pthread_mutex_unlock(&m);`  | `with lock: ...`                                     |

### 3.13 El mismo servidor escrito en Python (modelo mental)

Si entiendes esto, entiendes la estructura del `servidor.c`. El código en C hace lo mismo, pero a mano (manejo de
errores, memoria, buffer de líneas):

```python
import socket, threading

lock = threading.Lock()
clientes_activos = 0

def atender_cliente(conn, addr):              # == atender_cliente() en C (un hilo por cliente)
    global clientes_activos
    lector = conn.makefile("r")               # == LectorLineas: arma líneas a partir del flujo TCP
    conn.sendall(b"BIENVENIDO 1 listo\n")
    try:
        for linea in lector:                  # recv bloqueante; el for termina cuando recv da b'' (FIN)
            linea = linea.rstrip("\r\n")
            if linea == "SALIR":
                conn.sendall(b"ADIOS Hasta luego\n")
                break
            elif linea.startswith("BUSCAR "):
                _, criterio, termino = linea.split(" ", 2)
                procesar_busqueda(conn, criterio, termino)   # recorre el CSV y envía REG.../FIN
            else:
                conn.sendall(b"ERR Comando desconocido\n")
    except (ConnectionResetError, BrokenPipeError, TimeoutError):
        pass                                  # desconexión inesperada
    finally:
        conn.close()                          # SIEMPRE se cierra el socket del cliente
        with lock:
            clientes_activos -= 1

s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)    # socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)   # setsockopt()
s.bind(("0.0.0.0", 5000))                                 # bind()
s.listen(16)                                              # listen()
while True:
    conn, addr = s.accept()                               # accept(): bloquea
    with lock:
        clientes_activos += 1
    threading.Thread(target=atender_cliente, args=(conn, addr), daemon=True).start()
```

> Diferencia importante: en Python el GIL impide que dos hilos ejecuten código Python a la vez. En C **no hay GIL**:
> los hilos del servidor corren de verdad en paralelo en núcleos distintos (lo observamos: tres hilos al 94 % de
> CPU cada uno a la vez).

---

## 4. Conceptos de sistemas operativos que necesitas

### 4.1 Proceso e hilo

- **Proceso**: un programa en ejecución. Tiene su propio espacio de memoria, su **tabla de descriptores de
  archivo**, su PID, su directorio actual, sus manejadores de señales…
- **Hilo**: una línea de ejecución **dentro** de un proceso. Todos los hilos de un proceso **comparten** la memoria
  (variables globales, heap), los descriptores de archivo y los manejadores de señales; cada hilo tiene **su propia
  pila**, sus registros de CPU (incluido el contador de programa), su `errno` y su máscara de señales.
- En Linux cada hilo es una "tarea" del kernel con su propio **TID** (Thread ID). El hilo principal tiene TID = PID.
  `ps -L` los muestra en la columna `LWP` (Light Weight Process) y `NLWP` es cuántos hilos tiene el proceso.
- `PPID`: el PID del proceso padre (la shell que lanzó el programa).

| Comparten todos los hilos del servidor              | Propio de cada hilo                                    |
|-----------------------------------------------------|--------------------------------------------------------|
| Código del programa                                 | Pila: `lector`, `linea`, `motivo`, `campos`, etc.      |
| Variables globales: `ruta_csv`, `segundos_inactividad`, `servidor_activo`, contadores, `mutex_estadisticas` | Registros de CPU y contador de programa |
| Heap (todos *podrían* ver cualquier `malloc`)       | `errno`                                                |
| Tabla de descriptores (todos los sockets, el CSV abierto) | Máscara de señales                               |
| Manejadores de señales                              | TID                                                    |
| PID, directorio de trabajo, `stdout`                | El `InfoCliente` *por diseño* (solo su hilo lo usa)    |

### 4.2 Descriptores de archivo y sockets

Un **descriptor de archivo** (file descriptor, *fd*) es un número entero pequeño que el kernel le da a un proceso
para referirse a algo abierto: un archivo, una terminal, una tubería (FIFO, como en la práctica 1)… **o un socket**.

- Cada proceso tiene una tabla: `0` = entrada estándar, `1` = salida estándar, `2` = error estándar. Lo siguiente
  que se abra recibe el número libre más bajo: por eso el socket de escucha es el **fd 3** y los clientes 4, 5, 6…
- `socket()` devuelve un fd. Por eso se cierra con el mismo `close()` que un archivo, y podrías usar `read()` y
  `write()` en lugar de `recv()` y `send()`. En Linux **"todo es un archivo"**.
- Se ve en `/proc/<pid>/fd/`: `3 -> socket:[19411]` (el número es el inodo del socket en el kernel).
- Como los hilos comparten la tabla de descriptores, el fd 4 que el hilo principal obtuvo con `accept()` es
  directamente utilizable por el hilo del cliente.
- Hay un límite de fds por proceso (`ulimit -n`, típicamente 1024). Si se agotan, `accept()` falla con `EMFILE`:
  por eso es crítico **cerrar** el socket de cada cliente que termina.

### 4.3 Llamadas al sistema (syscalls)

El programa corre en **modo usuario**; no puede tocar la tarjeta de red ni el disco directamente. Para eso pide al
kernel un servicio con una **llamada al sistema**: la CPU pasa a **modo kernel**, el kernel hace el trabajo y
devuelve un resultado.

- `socket`, `bind`, `listen`, `accept`, `connect`, `close`, `openat`, `read` son syscalls (las funciones de C con
  ese nombre son envoltorios finos de glibc).
- `send()` y `recv()` en x86-64 se implementan con las syscalls `sendto` y `recvfrom` (por eso así aparecen en
  `strace`).
- `pthread_create()` usa la syscall `clone3` (o `clone`), que crea una nueva tarea que comparte memoria con la
  actual.
- `fopen`, `getline`, `printf` son funciones de biblioteca (stdio) que internamente llaman a `openat`, `read`,
  `write`, con buffers para hacer menos syscalls.

### 4.4 TCP/IP en lo que importa

- **IP** lleva paquetes de un computador a otro (direcciones como `192.168.1.50`).
- El **puerto** (0–65535) identifica a qué programa va dentro del computador. El servidor usa el 5000; el cliente
  recibe un **puerto efímero** (p. ej. 36228) que el kernel asigna en `connect()`.
- Una conexión TCP se identifica por la **4-tupla**: (IP cliente, puerto cliente, IP servidor, puerto servidor). Por
  eso muchos clientes pueden conectarse al mismo puerto 5000: cada conexión tiene una tupla distinta.
- **TCP** ofrece un canal **confiable, ordenado y bidireccional de bytes**: retransmite lo perdido, ordena, controla
  el flujo. Pero **no conserva límites de mensaje** (ver 6.4).
- **Saludo de tres vías (three-way handshake)**: `SYN` → `SYN-ACK` → `ACK`. Lo hace el kernel: el cliente dentro
  de `connect()`; el servidor por su cuenta, dejando la conexión lista en la cola de `listen()`. `accept()` solo la
  retira de esa cola.
- **Cierre**: cada lado envía `FIN` cuando hace `close()`. Quien recibe un FIN ve que `recv()` devuelve **0**.
- **RST** (reset): cierre abrupto. Pasa, por ejemplo, si se cierra un socket que tenía datos sin leer, o si llegan
  datos a una conexión que ya no existe. Quien lo recibe ve `ECONNRESET`.
- **TIME_WAIT**: el lado que cierra primero deja la conexión en este estado ~60 s para absorber paquetes
  retrasados. Si es el servidor, al reiniciarlo `bind()` fallaría con `EADDRINUSE` → por eso `SO_REUSEADDR`.
- **Buffers del kernel**: cada socket tiene un buffer de envío y uno de recepción en el kernel. `send()` solo copia
  tus bytes al buffer de envío (no espera a que lleguen); `recv()` saca bytes del buffer de recepción.
- **Orden de bytes**: los números en las cabeceras de red van en *big-endian* ("orden de red"). Los PC x86 son
  *little-endian*. `htons()` (host to network short) convierte el puerto; `htonl()` la IP; `ntohs()` al revés.

### 4.5 Bloqueo y estados de un hilo

Una llamada **bloqueante** (`accept`, `recv`, `connect`, `fgets` del teclado) hace que el hilo **duerma** dentro
del kernel hasta que pase algo. Mientras duerme:
- Su estado es **S** (*sleeping*, sueño interrumpible) en `ps`/`top`.
- **No consume CPU**: el kernel lo saca de la cola de ejecución y lo pone en una *cola de espera* del socket. No es
  un ciclo `while not hay_datos: pass` (eso sería *espera activa*).
- La columna `WCHAN` de `ps` dice en qué función del kernel está dormido: `inet_csk_accept` (accept) y `wait_woken`
  (recv de TCP), como se observó.
- Lo despierta: la llegada de datos/conexión, un FIN, un RST, un timeout configurado o una señal.

Otros estados: **R** (ejecutando o listo para ejecutarse), **D** (sueño no interrumpible, típicamente E/S de disco),
**Z** (zombi: terminó pero el padre no ha recogido su estado), **T** (detenido). La `l` en `Sl` significa
"multihilo" y el `+` "en primer plano de la terminal".

### 4.6 Señales

Una señal es una notificación asíncrona del kernel a un proceso:
- `SIGINT`: Ctrl+C. Acción por defecto: terminar.
- `SIGTERM`: `kill <pid>`. Terminar.
- `SIGKILL`: `kill -9`. Termina **sin posibilidad de manejarla**.
- `SIGPIPE`: escribir en una conexión cuyo otro extremo ya cerró. Acción por defecto: **terminar el proceso**. Un
  servidor debe ignorarla, o un cliente que se va de golpe tumbaría todo el servidor.

Un **manejador** es una función que se ejecuta cuando llega la señal (`sigaction`). En un proceso multihilo, una
señal dirigida al proceso la recibe **algún** hilo que no la tenga bloqueada; por eso los hilos de atención se
crean con `SIGINT`/`SIGTERM` bloqueadas (ver 8.6).

---

## 5. Arquitectura del proyecto

### 5.1 Archivos y dependencias

```
                 common.h  (constantes del protocolo, LectorLineas, prototipos)
                /    |     \
               /     |      \
     servidor.c  protocolo.c  cliente.c
          \         /   \        /
           \       /     \      /
          [servidor]      [cliente]          generar_dataset.c → [generar_dataset]
```

- `common.h` es el "contrato": las palabras del protocolo están definidas **una sola vez**, así cliente y servidor no
  pueden desincronizarse.
- `protocolo.c` es código compartido de red (enviar todo, recibir líneas).
- `servidor.c` y `cliente.c` contienen cada uno su `main`.

### 5.2 Línea de tiempo de una sesión completa (llamadas al sistema)

```
        CLIENTE                                   SERVIDOR
                                     hilo principal          hilo del cliente
                                     socket()   -> fd 3
                                     setsockopt(SO_REUSEADDR)
                                     bind(0.0.0.0:5000)
                                     listen(fd 3, 16)
                                     accept(fd 3) ... [BLOQUEADO]
socket() -> fd 3
connect(IP:5000) ---- SYN ------------>
                 <--- SYN-ACK --------   (el kernel completa el saludo
                 ---- ACK ------------>   y encola la conexión)
connect() retorna 0                  accept() retorna fd 4
                                     malloc(InfoCliente)
                                     pthread_create() ───────────────► (nace el hilo)
                                     pthread_detach()                  send("BIENVENIDO 1 ...\n")
                                     accept(fd 3) ... [BLOQUEADO]      recv(fd 4) ... [BLOQUEADO]
recv() <- "BIENVENIDO 1 ...\n"
[usuario elige opción 3]
send("BUSCAR ID track_0001\n") --------------------------------------> recv() retorna
                                                                        fopen(csv) -> fd 5
                                                                        getline() ... (read)
                                                                        send("REG ...\n")
                                                                        fclose()
recv() <- "REG ...\n"  <----------------------------------------------- send("FIN 1 1\n")
recv() <- "FIN 1 1\n"                                                   recv(fd 4) ... [BLOQUEADO]
[usuario elige 4]
send("SALIR\n") -----------------------------------------------------> recv() retorna "SALIR"
recv() <- "ADIOS Hasta luego\n" <------------------------------------- send("ADIOS ...\n")
close(fd 3) ---- FIN -------------------------------------------------> close(fd 4)
                                                                        mutex: clientes_activos--
                                                                        free(InfoCliente)
                                                                        return NULL (el hilo termina)
```

---

## 6. El protocolo de comunicación en detalle

### 6.1 Formato

- **Texto ASCII**, un mensaje por **línea** terminada en `\n` (se tolera `\r\n`).
- Primera palabra = tipo de mensaje. Lo que sigue = parámetros.
- Longitud máxima de una línea: `MAX_LINEA_PROTOCOLO` = 1024 bytes.

| Dirección | Mensaje                      | Parámetros                                           |
|-----------|------------------------------|------------------------------------------------------|
| C → S     | `BUSCAR <CRITERIO> <texto>`  | CRITERIO ∈ {ARTISTA, GENERO, ID}; texto puede tener espacios |
| C → S     | `SALIR`                      | —                                                    |
| S → C     | `BIENVENIDO <id> <texto>`    | número de cliente asignado                           |
| S → C     | `REG <7 campos separados por \|>` | id, título, artista, género, fecha, explícito, duración_ms |
| S → C     | `FIN <enviados> <total>`     | registros enviados (≤ 25) y coincidencias totales    |
| S → C     | `NADA`                       | —                                                    |
| S → C     | `ERR <texto>`                | descripción del error; la conexión sigue             |
| S → C     | `ADIOS <motivo>`             | el servidor cierra la conexión después de enviarlo   |

**Cómo se distingue cada cosa** (lo que pide el enunciado):
- *Consulta*: línea que empieza por `BUSCAR`.
- *Parámetros*: segunda palabra (criterio) y el resto de la línea (término).
- *Respuesta*: cero o más `REG` cerradas por exactamente una línea `FIN`, `NADA` o `ERR`. El cliente sabe que la
  respuesta terminó cuando ve una de esas tres.
- *Orden de terminación*: `SALIR` (y su confirmación `ADIOS`).

### 6.2 Por qué un protocolo de texto con `\n` (y no `struct` binarias como en la práctica 1)

En la práctica 1 se mandaban `struct Request` completas por la FIFO, en la misma máquina. Por la red eso es
peligroso:
- Dos computadores pueden tener distinto **orden de bytes**, distinto tamaño de `int` o distinto **relleno**
  (padding) del compilador dentro de la `struct`.
- Y lo más importante: TCP puede **partir** la `struct` en varios `recv()`, así que igual habría que reconstruirla.

El texto con delimitador `\n` es independiente de la arquitectura, se puede leer en `strace`/`tcpdump` y probar con
`nc`. La desventaja es que los datos no pueden contener `\n` (no pasa: el cliente lee con `fgets`, que corta en
`\n`) ni `|` dentro de los campos (el servidor reemplaza `|` por `/` por si acaso).

### 6.3 Ejemplo de sesión completa

```
S: BIENVENIDO 3 Servidor de consultas Spotify listo
C: BUSCAR ARTISTA artist 164
S: REG track_0001|Hit Song 1|Artist 164|Hip-Hop|2026-06-26|1|219088
S: REG ...                     (6 registros en total)
S: FIN 6 6
C: BUSCAR GENERO k-pop
S: REG ...                     (25 registros)
S: FIN 25 59                   (había 59, se enviaron 25)
C: BUSCAR ID no_existe
S: NADA
C: BUSCAR COLOR rojo
S: ERR Criterio desconocido: COLOR
C: SALIR
S: ADIOS Hasta luego
   (el servidor cierra el socket)
```

### 6.4 El problema del flujo de bytes y cómo lo resolvemos

TCP garantiza que los bytes llegan **todos, en orden y sin errores**, pero no garantiza **cómo se agrupan**. Si el
cliente hace dos `send()`:

```
send("BUSCAR ID track_0001\n")        send("SALIR\n")
```
el servidor puede recibir, por ejemplo:
```
recv() -> "BUSCAR ID tra"
recv() -> "ck_0001\nSALIR\n"
```
o todo junto en un solo `recv()`, o byte a byte. Motivos: el tamaño de los segmentos TCP (MSS), el algoritmo de
Nagle que agrupa envíos pequeños, el momento en que se llama a `recv()` respecto a la llegada de los paquetes, el
espacio en los buffers…

**Solución en `recibir_linea()`**: cada conexión tiene un `LectorLineas` con un buffer. Ejemplo paso a paso:

```
Estado inicial:  buffer = ""                                        usados = 0

recv() trae "BUSCAR ID tra"     → buffer = "BUSCAR ID tra"          usados = 13
   ¿hay '\n'? No → otro recv()
recv() trae "ck_0001\nSALIR\n"  → buffer = "BUSCAR ID track_0001\nSALIR\n"   usados = 27
   ¿hay '\n'? Sí, en la posición 20
   → entrega "BUSCAR ID track_0001"
   → mueve el resto al inicio: buffer = "SALIR\n"                   usados = 6

Siguiente llamada:
   ¿hay '\n'? Sí (¡sin llamar a recv!) → entrega "SALIR", buffer = ""   usados = 0
```

Y para **enviar**, `send()` puede aceptar menos bytes de los pedidos (si el buffer de envío del kernel está casi
lleno), así que `enviar_todo()` repite hasta que salen todos:

```c
while (pendientes > 0) {
    enviados = send(fd, p, pendientes, MSG_NOSIGNAL);
    ...
    p += enviados; pendientes -= enviados;
}
```

Se comprobó en la práctica con `DEPURAR=1`: un mensaje enviado en tres trozos llegó como `recv()` de 7, 7 y 13
bytes, y el último traía el final de un mensaje y el siguiente mensaje completo.

### 6.5 Límites y validaciones

- Línea de más de 1024 bytes sin `\n` → el servidor responde `ADIOS Mensaje demasiado largo` y cierra. Protege al
  servidor de un cliente que mande basura infinita.
- El cliente no deja enviar términos vacíos y limita el término a 200 caracteres.
- `MAX_RESULTADOS` = 25 registros por consulta: con el dataset grande `BUSCAR GENERO pop` encuentra 250 320 filas;
  mandarlas todas inundaría la pantalla. El servidor sigue contando para informar el total.

---

## 7. Recorrido del código, archivo por archivo

### 7.1 `common.h`

- **Constantes**: `PUERTO_POR_DEFECTO` (5000), `CSV_POR_DEFECTO`, `MAX_LINEA_PROTOCOLO` (1024), `MAX_RESULTADOS`
  (25), `BACKLOG` (16), `NUM_CAMPOS` (7).
- **Palabras del protocolo**: `CMD_BUSCAR`, `CMD_SALIR`, `CRIT_ARTISTA`, `CRIT_GENERO`, `CRIT_ID`, `RESP_*`,
  `SEPARADOR_CAMPOS`.
- **`enum` de columnas** del CSV (`CAMPO_ID` = 0 … `CAMPO_DURACION` = 6), para escribir `campos[CAMPO_ARTISTA]` en
  vez de `campos[2]`.
- **`LectorLineas`**: `fd` + `buffer[1024]` + `usados`. Una por conexión.
- **Códigos de `recibir_linea`**: `LINEA_OK` (1), `LINEA_CERRADA` (0), `LINEA_ERROR` (-1), `LINEA_LARGA` (-2).
- **Prototipos** de las funciones de `protocolo.c`.

### 7.2 `protocolo.c`

| Función            | Qué hace                                                                                   |
|--------------------|--------------------------------------------------------------------------------------------|
| `depuracion_activa`| Devuelve 1 si existe la variable de entorno `DEPURAR=1` (`getenv` ≈ `os.environ.get`)      |
| `enviar_todo`      | Ciclo de `send()` hasta enviar `n` bytes. `EINTR` → reintenta. Otro error → `-1`. Usa `MSG_NOSIGNAL` |
| `enviar_linea`     | `vsnprintf` del formato, añade `\n`, llama a `enviar_todo`. Trunca si no cabe, pero siempre termina en `\n` |
| `lector_iniciar`   | `usados = 0`, guarda el fd                                                                 |
| `recibir_linea`    | El algoritmo de 6.4. Devuelve `LINEA_*`. Quita `\r` final. Detecta línea demasiado larga    |

Detalles de `recibir_linea` que conviene saber explicar:
- `recv(fd, buffer + usados, sizeof(buffer) - usados, 0)`: lee **a continuación** de lo que ya había, pidiendo como
  máximo el espacio libre. El último `0` son las banderas (ninguna).
- Retorno de `recv`: `> 0` = bytes recibidos (pueden ser **menos** de los pedidos); `0` = el otro extremo cerró
  (FIN); `-1` = error, motivo en `errno`.
- `memmove` y no `memcpy` para desplazar el resto, porque origen y destino se solapan.
- `errno == EINTR` → se reintenta: una señal interrumpió la espera, no es un error real.

### 7.3 `servidor.c`

**Tipos y globales**

- `InfoCliente` { `fd`, `id`, `ip`, `puerto` }: datos de un cliente; se crea con `malloc` por cada `accept`.
- `Criterio`: `enum` con `CRITERIO_ARTISTA`, `CRITERIO_GENERO`, `CRITERIO_ID`, `CRITERIO_INVALIDO`.
- `ruta_csv`, `segundos_inactividad`: configuración. Se escriben en `main` **antes** de crear hilos y luego solo
  se leen → no necesitan mutex (leer a la vez no causa problemas; el problema es leer **y escribir** a la vez).
- `servidor_activo`: bandera que pone en 0 el manejador de `SIGINT`.
- `mutex_estadisticas` + `clientes_activos`, `clientes_totales`, `consultas_totales`: datos compartidos y
  modificados por varios hilos → **siempre** se tocan entre `pthread_mutex_lock` y `pthread_mutex_unlock`.

**Funciones auxiliares**

| Función                         | Qué hace |
|---------------------------------|----------|
| `obtener_tid`                   | `syscall(SYS_gettid)`: el TID del hilo (el que se ve en `ps -L`) |
| `registrar`                     | `printf` con prefijo `[SERVIDOR][cliente #n ip:puerto][TID x]`. Usa `flockfile/funlockfile` para que las líneas de distintos hilos no se mezclen |
| `convertir_entero`              | `strtol` validado (todo el texto debe ser número y estar en rango) |
| `contiene_sin_mayusculas`       | ¿`texto` contiene `patron`? sin distinguir mayúsculas (≈ `patron.lower() in texto.lower()`) |
| `manejar_senal_terminacion`     | Manejador de SIGINT/SIGTERM: solo `servidor_activo = 0` |
| `configurar_senales`            | `sigaction` para SIGINT y SIGTERM **sin `SA_RESTART`** e ignora SIGPIPE |

**`crear_socket_escucha(puerto)`**

```c
fd = socket(AF_INET, SOCK_STREAM, 0);          // 1. crear socket TCP/IPv4
setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, ...); // 2. permitir reusar el puerto
direccion.sin_family = AF_INET;
direccion.sin_addr.s_addr = htonl(INADDR_ANY); //    0.0.0.0 = todas las interfaces
direccion.sin_port = htons(puerto);            //    puerto en orden de red
bind(fd, &direccion, sizeof(direccion));       // 3. asociar IP:puerto
listen(fd, BACKLOG);                           // 4. modo pasivo, cola de 16
```
Si cualquiera falla: `perror`, `close(fd)` y devuelve -1 (no deja descriptores abiertos).

**`configurar_socket_cliente(info)`**

- `SO_RCVTIMEO` (si se pasó `segundos_inactividad`): `recv` deja de esperar a los N segundos con `EAGAIN`.
- `SO_KEEPALIVE` + `TCP_KEEPIDLE=30`, `TCP_KEEPINTVL=5`, `TCP_KEEPCNT=3`: detectar equipos que desaparecieron
  (cable desconectado, equipo apagado) en ~45 s. Sin esto, un `recv` podría esperar **para siempre**, porque si el
  otro equipo simplemente desaparece no llega ni FIN ni RST.

**`mostrar_direcciones_locales`**: `getifaddrs` lista las interfaces; se imprimen las IPv4 con `inet_ntop`
(convierte la IP binaria a texto `"a.b.c.d"`).

**Búsqueda**

- `criterio_desde_texto`: `"ARTISTA"` → `CRITERIO_ARTISTA`, etc.
- `separar_campos_csv(linea, campos, 7)`: quita `\r\n`, cambia `|` por `/`, y reemplaza cada `,` por `\0` dejando en
  `campos[i]` un puntero al inicio de cada columna. ≈ `linea.rstrip().split(",")` pero **sin copiar** nada.
- `fila_coincide`: ARTISTA y GENERO por "contiene" sin mayúsculas; ID por igualdad exacta (`strcmp`).
- `procesar_busqueda(info, criterio, termino)`:
  1. `fopen` del CSV → **cada consulta tiene su propio `FILE*`** (su propio fd y su propia posición de lectura).
  2. `getline` descarta la cabecera.
  3. Ciclo `while (getline(...) != -1)`: separa, compara, si coincide suma al total y, si no se ha llegado a 25,
     envía `REG ...`. Si es por ID, `break` tras el primero (el ID es único).
  4. Si un `enviar_linea` falla (el cliente se fue a mitad de la respuesta) → sale con -1.
  5. `free(linea)`, `fclose`.
  6. Envía `NADA` si `total == 0`, si no `FIN enviados total`.

**`atender_cliente(void *argumento)` — el hilo**

```
info = argumento
lector_iniciar
enviar BIENVENIDO
mientras continuar:
    estado = recibir_linea(...)                 ← AQUÍ el hilo pasa casi todo su tiempo, dormido en recv
    LINEA_CERRADA → motivo "desconexión remota (recv() devolvió 0)" → salir
    LINEA_ERROR   → EAGAIN: enviar ADIOS por inactividad; otro: "desconexión inesperada (ECONNRESET/ETIMEDOUT)" → salir
    LINEA_LARGA   → enviar ADIOS → salir
    "SALIR"       → enviar ADIOS → motivo "desconexión normal" → salir
    "BUSCAR c t"  → validar → mutex: consultas_totales++ → procesar_busqueda → si falla el envío: salir
    otra cosa     → enviar ERR (la conexión sigue)
LIMPIEZA (siempre, por cualquier camino):
    close(info->fd)
    mutex: clientes_activos--
    registrar motivo
    free(info)
    return NULL
```
Clave: **todas** las salidas del ciclo son `break`, así que **todas** pasan por la misma limpieza. No hay forma de
que un hilo termine sin cerrar su socket ni liberar su memoria.

**`main` — el hilo principal**

1. Lee argumentos (`puerto`, `archivo_csv`, `segundos_inactividad`) y los valida.
2. `stat` + `fopen`/`fclose` del CSV: falla pronto si no existe (no lo lee).
3. `configurar_senales()`.
4. `crear_socket_escucha()`. Imprime PID, puerto, tamaño del CSV y las IPs locales.
5. **Ciclo de aceptación** mientras `servidor_activo`:
   - `accept()` (bloquea). Si devuelve -1: `EINTR` → `continue` (vuelve a mirar la bandera); otro error →
     `perror` y `continue` (un fallo en `accept` **no** detiene el servidor; con `EMFILE` espera 1 s).
   - `malloc(InfoCliente)` y lo llena (`ntohs` del puerto, `inet_ntop` de la IP).
   - `configurar_socket_cliente`.
   - mutex: `clientes_activos++`, `clientes_totales++` (antes de crear el hilo: si se hiciera dentro, un hilo muy
     rápido podría restar antes de sumar).
   - Bloquea SIGINT/SIGTERM → `pthread_create` → restaura la máscara.
   - Si `pthread_create` falla: cierra el fd, `free(info)`, descuenta, sigue.
   - `pthread_detach`.
6. Al salir del ciclo (Ctrl+C): `close(fd_escucha)`, imprime estadísticas y `return` → el proceso termina; el kernel
   cierra los sockets que queden y termina los hilos.

### 7.4 `cliente.c`

| Función               | Qué hace |
|-----------------------|----------|
| `recortar_espacios`   | ≈ `s.strip()` en el lugar |
| `leer_teclado`        | Muestra un mensaje, `fgets` (≈ `input()`), quita `\n`, descarta el sobrante si la línea era muy larga. -1 si EOF (Ctrl+D) |
| `conectar_servidor`   | `getaddrinfo(servidor, puerto)` → lista de direcciones; prueba `socket` + `connect` con cada una hasta que una funcione; `freeaddrinfo` |
| `mostrar_extremos`    | `getsockname` (mi IP:puerto) y `getpeername` (IP:puerto del servidor) |
| `mostrar_registro`    | Separa el `REG` por `|` y lo imprime bonito (duración ms → min:seg) |
| `recibir_respuesta`   | Lee líneas hasta `FIN`/`NADA`/`ERR`. `REG` → mostrar. `ADIOS` o conexión cerrada → -1 |
| `main`                | IP y puerto (argumentos o teclado) → conectar → leer `BIENVENIDO` → ciclo de menú → `SALIR` → `ADIOS` → `close` |

Puntos para explicar:
- **`getaddrinfo`** traduce un **nombre** (`pc-lab3`, `localhost`) o una IP en texto a la estructura binaria que
  necesita `connect`. Por eso el cliente acepta "IP o nombre del servidor", como pide el enunciado.
- **`connect`** bloquea hasta que termina el saludo TCP. Errores típicos: `ECONNREFUSED` (equipo alcanzable pero
  nadie escucha en ese puerto: el kernel del servidor responde RST), `ETIMEDOUT`/`EHOSTUNREACH` (equipo no responde
  o firewall que descarta).
- El cliente **no llama a `bind`**: el kernel le asigna IP de origen y un puerto efímero automáticamente en
  `connect`.
- `signal(SIGPIPE, SIG_IGN)`: si el servidor murió y el cliente escribe, en vez de morir en silencio, `send`
  devuelve `EPIPE` y se informa.
- Si el usuario cierra la entrada (Ctrl+D) se hace el mismo cierre ordenado que con la opción 4.
- Limitación conocida: mientras el cliente espera que el usuario escriba en el menú (`fgets`), no está leyendo el
  socket; si el servidor cierra en ese momento, el cliente se entera al enviar la siguiente consulta.

### 7.5 `generar_dataset.c`

`./generar_dataset salida.csv N [semilla]` escribe la cabecera y `N` filas aleatorias pero **reproducibles**
(`srand(semilla)`): IDs `track_0000001…`, títulos con palabras, 500 artistas, los 8 géneros del original, fechas
1990–2026, explícito 0/1, duración 90–420 s. Comprueba el retorno de `fprintf` y de `fclose` (si el disco se llena,
`fclose` es donde suele aparecer el error).

### 7.6 `Makefile`

- Variables: `CC`, `CFLAGS`, `HILOS = -pthread`, `FILAS`.
- Regla `objetivo: dependencias` seguida de la orden (con **tabulador**, no espacios). Ej.:
  `servidor: servidor.o protocolo.o` → si cambia alguno de los `.o`, se vuelve a enlazar.
- `$@` = el nombre del objetivo.
- `.PHONY`: objetivos que no son archivos (`all`, `clean`, `dataset`).
- `-D_GNU_SOURCE`: activa las funciones POSIX/GNU que no son C estándar (`getline`, `getaddrinfo`, `flockfile`,
  `syscall`, `getifaddrs`, `TCP_KEEPIDLE`…).

---

## 8. Hilos en profundidad

### 8.1 ¿Por qué un hilo por cliente?

Sin hilos, el servidor haría `accept` → atender a ese cliente hasta que se vaya → `accept` al siguiente. Como `recv`
bloquea, **mientras un cliente piensa qué buscar, nadie más puede ni conectarse**. Con un hilo por cliente:
- El hilo principal **solo** hace `accept` y vuelve a esperar → el servidor siempre acepta nuevas conexiones.
- Cada hilo puede bloquearse en su `recv` sin afectar a los demás: el kernel planifica cada hilo por separado.
- Varias búsquedas corren **en paralelo** en distintos núcleos.

Alternativas (por si preguntan):
| Modelo                         | Ventajas                                   | Desventajas                                 |
|--------------------------------|--------------------------------------------|---------------------------------------------|
| Iterativo (sin concurrencia)   | Simplísimo                                 | Un cliente a la vez                          |
| `fork()` un proceso por cliente| Aislamiento total (un fallo no afecta a otros) | Más pesado; compartir datos requiere IPC |
| **Un hilo por cliente** (este) | Simple, comparte memoria fácilmente        | Miles de clientes = miles de hilos (memoria, cambios de contexto) |
| *Pool* de hilos + cola         | Número de hilos acotado                    | Más complejo                                 |
| `select`/`poll`/`epoll` (un hilo, E/S no bloqueante) | Escala a muchas conexiones | Mucho más complejo de programar          |

### 8.2 `pthread_create` y por qué el argumento va en `malloc`

```c
int pthread_create(pthread_t *hilo, const pthread_attr_t *atributos,
                   void *(*funcion)(void *), void *argumento);
```
- `&hilo`: donde se guarda el identificador del hilo creado.
- `NULL`: atributos por defecto (pila de 8 MB *virtuales*, *joinable*).
- `atender_cliente`: la función que ejecutará el hilo. Debe recibir `void *` y devolver `void *`.
- `info`: el argumento que recibirá la función.

**¿Por qué `malloc` y no una variable local?** Si `main` hiciera:
```c
InfoCliente info;                // variable local en la pila de main
info.fd = fd_cliente;
pthread_create(&hilo, NULL, atender_cliente, &info);   // ¡MAL!
```
el hilo recibe la **dirección** de `info`, pero `main` vuelve inmediatamente a `accept`, y en la siguiente conexión
**sobrescribe** `info` con el nuevo cliente… puede que antes de que el primer hilo la haya leído. Dos hilos
terminarían atendiendo el mismo fd. Con `malloc`, cada cliente tiene su propia copia en el heap, y el hilo la
libera al terminar (el "dueño" pasa del hilo principal al hilo de atención).

### 8.3 `pthread_detach` vs. `pthread_join`

Cuando un hilo termina, quedan recursos (su pila, su estado de salida) hasta que alguien los "recoge":
- `pthread_join(hilo, &resultado)`: el que llama **espera** a que el hilo termine y recoge su resultado (≈
  `t.join()`). Pero el hilo principal está ocupado en `accept`: si hiciera `join`, se bloquearía esperando a un
  cliente y dejaría de aceptar a otros.
- `pthread_detach(hilo)`: "no voy a esperar a este hilo; cuando termine, libera sus recursos tú solo". Es lo
  adecuado para hilos independientes como los de atención. Es el diseño elegido.

Si no se hiciera ni `join` ni `detach`, cada hilo terminado dejaría recursos sin liberar (parecido a un proceso
zombi): una fuga que con muchos clientes agotaría la memoria.

### 8.4 Recursos compartidos y condiciones de carrera

Una **condición de carrera** ocurre cuando dos hilos acceden a la misma variable a la vez, al menos uno escribe, y
el resultado depende del orden. `clientes_activos++` parece una sola operación, pero son tres: **leer** el valor,
**sumar** 1, **escribir**. Con dos hilos:

```
clientes_activos = 5
Hilo A: lee 5
Hilo B: lee 5
Hilo A: suma → 6, escribe 6
Hilo B: suma → 6, escribe 6        ← se "perdió" un incremento: debería ser 7
```

La solución es un **mutex** (exclusión mutua): solo un hilo a la vez puede estar entre `lock` y `unlock` (la
**sección crítica**); los demás esperan dormidos en `lock`.

```c
pthread_mutex_lock(&mutex_estadisticas);
clientes_activos--;
int activos_restantes = clientes_activos;   // copiar el valor para usarlo fuera
pthread_mutex_unlock(&mutex_estadisticas);
registrar(info, "... Clientes activos: %d", activos_restantes);   // imprimir FUERA del mutex
```
Buenas prácticas aplicadas: la sección crítica es mínima (no se imprime ni se hace E/S dentro), y siempre se hace
`unlock` (no hay `return` entre `lock` y `unlock`).

¿Qué **no** necesita mutex y por qué?
- `ruta_csv`, `segundos_inactividad`: solo se leen después de crear los hilos.
- `siguiente_id`: solo lo usa el hilo principal.
- El CSV: cada consulta abre su propio `FILE*`. Si los hilos compartieran un único `FILE*`, uno movería la posición
  de lectura del otro y habría que protegerlo con un mutex (y las búsquedas ya no serían paralelas).
- `LectorLineas`, `linea`, `campos`: están en la pila de cada hilo.
- `stdout`: `printf` de glibc ya es seguro con hilos (bloquea internamente). `flockfile` se usa solo para que una
  línea compuesta por varios `printf` salga entera.

Otros problemas de concurrencia que podrían aparecer si se modificara información compartida (pregunta del PDF):
- **Lecturas inconsistentes**: un hilo lee un registro a medio escribir por otro.
- **Interbloqueo (deadlock)**: el hilo A tiene el mutex 1 y espera el 2; el B tiene el 2 y espera el 1 → ambos
  esperan para siempre. Se evita tomando los mutex siempre en el mismo orden.
- **Inanición**: un hilo nunca consigue el recurso.
- Si varios hilos **escribieran** el CSV, habría que serializar las escrituras (mutex o `flock`) y los lectores
  podrían ver líneas a medio escribir (se usaría un *read-write lock*: `pthread_rwlock_t`).

Se verificó con **ThreadSanitizer** (`gcc -fsanitize=thread`), con consultas simultáneas: no reportó carreras.

### 8.5 ¿Qué pasa si un cliente se conecta y no envía nada?

Su hilo queda **dormido en `recv`** (estado S, `wchan = wait_woken`): **no consume CPU**, pero sí ocupa recursos: un
hilo (su pila: memoria virtual reservada, poca memoria real), un descriptor de archivo y los buffers del socket en el
kernel. Los demás clientes **no se ven afectados**. El problema sería que miles de clientes así agoten hilos o
descriptores (un ataque de denegación de servicio sencillo). Mitigaciones:
- El tercer argumento del servidor: `./servidor 5000 track_metadata.csv 60` → tras 60 s sin solicitudes,
  `recv` vuelve con `EAGAIN`, el servidor envía `ADIOS Conexion cerrada por inactividad` y cierra.
- Limitar el número de clientes simultáneos (ver 12.4).
- *Keepalive* **no** cierra a un cliente vivo e inactivo (su kernel responde las sondas); solo detecta equipos
  desaparecidos.

### 8.6 Señales y la máscara de los hilos

Al pulsar Ctrl+C el kernel envía `SIGINT` **al proceso**; la recibe **un hilo cualquiera** que no la tenga
bloqueada. Si la recibiera un hilo de atención, el `accept` del hilo principal no se interrumpiría y el servidor no
se cerraría. Por eso:

```c
pthread_sigmask(SIG_BLOCK, &senales_terminacion, &mascara_anterior);  // bloquear en el principal
pthread_create(&hilo, NULL, atender_cliente, info);                   // el hilo nace con la máscara heredada
pthread_sigmask(SIG_SETMASK, &mascara_anterior, NULL);                // desbloquear en el principal
```
Resultado: los hilos de atención tienen `SIGINT`/`SIGTERM` bloqueadas y el kernel se las entrega al principal.
Como el manejador se instaló **sin `SA_RESTART`**, `accept` retorna -1 con `EINTR`, el ciclo ve
`servidor_activo == 0` y termina.

El manejador solo cambia una bandera porque dentro de un manejador solo se pueden llamar funciones
*async-signal-safe* (`printf` no lo es: si la señal llega mientras otro `printf` tiene tomado el bloqueo de
`stdout`, habría un interbloqueo).

---

## 9. Desconexiones y errores

### 9.1 Tabla completa

| Caso | Qué pasa en la red | Qué ve el hilo del servidor | Mensaje en el registro | Cómo reproducirlo |
|------|--------------------|-----------------------------|------------------------|-------------------|
| **Normal** | Cliente envía `SALIR`, servidor responde `ADIOS` y cierra | `recibir_linea` → `"SALIR"` | `desconexión normal (orden SALIR)` | Opción 4 del menú |
| **Remota** | El cliente cierra su socket: su kernel envía **FIN** | `recv()` devuelve **0** → `LINEA_CERRADA` | `desconexión remota (recv() devolvió 0)` | Ctrl+C o `kill -9 <pid_cliente>` |
| **Abortada** | El cliente envía **RST** | `recv()` = -1, `ECONNRESET` | `desconexión inesperada (recv: Connection reset by peer)` | `python3 -c "import socket,struct;s=socket.create_connection(('IP',5000));s.recv(99);s.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack('ii',1,0));s.close()"` |
| **Red perdida / equipo apagado** | No llega nada (ni FIN ni RST) | Tras ~45 s de keepalive: `recv()` = -1, `ETIMEDOUT` | `desconexión inesperada (recv: Connection timed out)` | Desconectar el cable/Wi-Fi del cliente y esperar |
| **Inactividad** (opcional) | Nada | `recv()` = -1, `EAGAIN` | `inactividad (N s sin solicitudes)` | `./servidor 5000 track_metadata.csv 10` y no escribir nada |
| **Cliente desaparece a mitad de una respuesta** | El servidor escribe a una conexión cerrada | `send()` = -1, `EPIPE` o `ECONNRESET` | `Error enviando resultados` + `desconexión inesperada (send: ...)` | Matar el cliente durante una búsqueda grande |
| **Mensaje gigante** | — | `LINEA_LARGA` | `error de protocolo (línea de más de 1024 bytes)` | `python3 -c "import socket;s=socket.create_connection(('IP',5000));s.recv(99);s.sendall(b'A'*3000);print(s.recv(99))"` |

En **todos** los casos el hilo hace: `close(fd)` → `clientes_activos--` → `free(info)` → termina. El hilo
principal sigue en `accept` y los otros hilos no se enteran.

> **Dato fino para la sustentación**: un cliente matado con `kill -9` o Ctrl+C **no** produce un error en el
> servidor, sino `recv() == 0`, porque al morir el proceso **el kernel del cliente** cierra sus descriptores y envía
> un FIN normal. Para ver un `ECONNRESET` hace falta un RST (como en la fila "Abortada"), y para ver un `ETIMEDOUT`
> hay que cortar la red.

### 9.2 Por qué un cliente nunca tumba al servidor

1. `SIGPIPE` ignorada + `MSG_NOSIGNAL` → escribir a un cliente muerto devuelve un error en vez de matar el proceso.
2. Todo error de un cliente se maneja **dentro de su hilo** (que termina) y no se propaga.
3. Los errores de `accept`, `malloc` y `pthread_create` se informan y el ciclo **continúa**.
4. Nunca se llama a `exit()` desde un hilo de atención (eso terminaría el proceso entero).
5. Cada hilo cierra su socket, así no se agotan los descriptores.

### 9.3 Cerrar el socket de un cliente vs. cerrar el socket de escucha

| `close(info->fd)` (socket de un cliente) | `close(fd_escucha)` (socket de escucha) |
|------------------------------------------|-----------------------------------------|
| Termina **esa** conversación (envía FIN a ese cliente) | Nadie **nuevo** puede conectarse (los intentos reciben RST → `Connection refused`) |
| Los demás clientes y el `accept` siguen igual | Las conexiones **ya aceptadas siguen funcionando**: son sockets independientes |
| Lo hace cada hilo de atención al terminar | Lo hace el hilo principal al apagar el servidor |

### 9.4 Errores en el cliente

- `getaddrinfo` falla → nombre no resuelto (mensaje con `gai_strerror`).
- `connect` falla → `Connection refused` / `timed out` / `No route to host`; sale con código 1.
- `recv() == 0` mientras espera una respuesta → "El servidor cerró la conexión".
- `ADIOS` inesperado (inactividad) → informa y termina.
- `send` falla (`EPIPE`) → informa y termina.
- `close` se comprueba al final.

---

## 10. Dataset y memoria

- El enunciado prohíbe cargar todo el CSV en memoria. El servidor nunca lo hace: en cada consulta lee **una línea a
  la vez** con `getline()` y la descarta antes de leer la siguiente. ≈ en Python:
  ```python
  with open(ruta) as f:
      next(f)                 # cabecera
      for linea in f:         # una línea a la vez, NO f.readlines()
          ...
  ```
- `getline(&linea, &capacidad, archivo)` reserva un buffer con `malloc` la primera vez y lo agranda con `realloc` si
  una línea no cabe; se reutiliza en cada vuelta y se libera con un solo `free` al final.
- **Medición**: con el dataset de 70 MB, el servidor tiene `VmRSS` ≈ 2 MB en reposo y ≈ 2.2 MB con tres búsquedas
  simultáneas. El tamaño del archivo no influye en la memoria del proceso.
- **Matiz que impresiona en la sustentación**: después de varias búsquedas, el comando `free -h` mostrará que
  la memoria "buff/cache" del sistema subió: el kernel guarda en la **caché de páginas** las partes del archivo
  leídas para que la próxima lectura sea más rápida. Esa memoria es del **kernel**, no del proceso (no cuenta en
  su `VmRSS`) y el kernel la libera si otro programa la necesita. Por eso la segunda búsqueda suele ser más rápida
  que la primera.
- Costo: cada búsqueda recorre todo el archivo (O(n)): ~0.3 s para 1 000 000 de filas. El enunciado no exige
  índices.

---

## 11. Herramientas de observación de Linux

Prepara dos terminales extra en el servidor (y una en el cliente). Obtén el PID con `pgrep servidor` (o `pidof
servidor`).

### `ps` — procesos e hilos
```bash
ps -o pid,ppid,stat,wchan:22,cmd -C servidor                  # el proceso
ps -L -o pid,lwp,nlwp,stat,pcpu,wchan:22,cmd -p $(pgrep servidor)   # sus hilos
```
Qué mirar: `NLWP` = 1 + número de clientes; `LWP` = TID (coincide con `[TID ...]` del registro); `STAT S` +
`WCHAN inet_csk_accept` (accept) / `wait_woken` (recv); durante una búsqueda grande, estado `R` y `%CPU` alto.

### `pstree`
```bash
pstree -p -t $(pgrep servidor)
```
Muestra `servidor(PID)` con sus hilos entre llaves `{servidor}(TID)`. Comparar con la práctica 1, donde había
procesos separados.

### `/proc/<pid>/`
```bash
P=$(pgrep servidor)
cat /proc/$P/status | grep -E "State|PPid|Threads|VmRSS"
ls -l /proc/$P/fd                    # descriptores: 3 = socket de escucha, 4.. = clientes
ls /proc/$P/task                     # un directorio por hilo
cat /proc/$P/task/*/wchan; echo      # dónde duerme cada hilo
cat /proc/$P/limits | grep "open files"
```

### `ss` (reemplazo moderno de `netstat`)
```bash
ss -tlnp                         # sockets TCP en escucha (LISTEN)
ss -tanp | grep 5000             # todas las conexiones del puerto 5000 con su proceso y fd
```
Columnas: `State` (LISTEN, ESTAB, TIME-WAIT, CLOSE-WAIT…), `Recv-Q`/`Send-Q` (bytes en los buffers; en LISTEN,
`Send-Q` es el backlog), direcciones local y remota.

### `lsof`
```bash
lsof -nP -p $(pgrep servidor)    # todo lo que tiene abierto
lsof -nP -i :5000                # quién usa el puerto 5000 (en ambos equipos)
```
Durante una búsqueda en el dataset grande se ve además el CSV abierto (un fd por cada hilo que está buscando).

### `strace` — llamadas al sistema
```bash
strace -f -e trace=socket,setsockopt,bind,listen,accept,accept4,clone,clone3,sendto,recvfrom,openat,close ./servidor
strace -p $(pgrep servidor)         # engancharse a un servidor ya en ejecución (puede requerir sudo)
strace -e trace=network ./cliente 192.168.1.50 5000
```
Qué deberías ver (verifícalo tú):
- `socket(AF_INET, SOCK_STREAM, IPPROTO_IP) = 3`, `setsockopt(3, SOL_SOCKET, SO_REUSEADDR, [1], 4) = 0`,
  `bind(3, {sa_family=AF_INET, sin_port=htons(5000), sin_addr=inet_addr("0.0.0.0")}, 16) = 0`, `listen(3, 16) = 0`.
- `accept(3, ...` **sin** `= resultado` mientras espera: el proceso está **dentro** de la syscall, bloqueado.
- Al conectar un cliente: `accept(...) = 4`, luego `clone3(...)` (el `pthread_create`), y en el nuevo hilo (con
  `-f` aparece `[pid TID]`): `sendto(4, "BIENVENIDO 1 ...\n", ...)` y `recvfrom(4, ` bloqueado.
- Por cada consulta: `openat(AT_FDCWD, "track_metadata.csv", O_RDONLY) = 5`, varios `read(5, ..., 4096)`,
  `sendto(4, "REG ...` y `close(5)`.
- Al irse el cliente: `recvfrom(4, "", ...) = 0` y `close(4)`.
- En el cliente: `socket`, `connect(3, {... sin_port=htons(5000) ...}) = 0`, `sendto`, `recvfrom`, `close`.

### `top` / `htop`
```bash
top -H -p $(pgrep servidor)      # -H: un renglón por hilo
htop -p $(pgrep servidor)        # tecla H para mostrar/ocultar hilos
```
En reposo todos los hilos en S con 0 % CPU; durante búsquedas en el dataset grande, los hilos que buscan suben.

### `ipcs`
Muestra recursos IPC de System V (colas de mensajes, semáforos, memoria compartida). **No aplica** a esta práctica:
los sockets no son IPC System V; su "herramienta equivalente" es `ss`/`lsof`. (Dilo así si te preguntan.)

### Extra: ver los paquetes
```bash
sudo tcpdump -i any -A port 5000     # se ven SYN/ACK/FIN y el texto del protocolo
```

---

## 12. Guía de sustentación

La sustentación vale **40 %** y el PDF dice que una solución que funciona pero no se sabe explicar puede
considerarse insuficiente. Aquí tienes respuestas listas y un guion de demostración.

### 12.1 Preguntas de la sección 5.2 (sockets)

**¿Qué función cumplen `socket()`, `bind()`, `listen()`, `accept()` y `connect()`?**
- `socket()`: pide al kernel crear un extremo de comunicación y devuelve un **descriptor**. Aquí: `AF_INET` (IPv4) +
  `SOCK_STREAM` (TCP). Todavía no está asociado a ninguna dirección ni conectado.
- `bind()`: asocia el socket a una dirección local **IP:puerto** (el servidor usa `0.0.0.0:5000`, todas sus
  interfaces). Así los clientes saben dónde encontrarlo.
- `listen()`: convierte el socket en **pasivo** (de escucha) y crea la cola de conexiones pendientes de tamaño
  `BACKLOG` (16). Desde aquí el kernel ya completa saludos TCP por su cuenta.
- `accept()`: retira la primera conexión completada de la cola y devuelve un **descriptor nuevo** conectado con ese
  cliente. El socket de escucha sigue intacto para aceptar a otros. Si la cola está vacía, **bloquea**.
- `connect()` (cliente): inicia el saludo de tres vías con el servidor y bloquea hasta completarlo o fallar. Asigna
  al cliente un puerto efímero.

**¿Qué relación existe entre un socket y un descriptor de archivo?**
En Linux un socket **es** un archivo abierto: `socket()` y `accept()` devuelven un entero que es un índice en la
tabla de descriptores del proceso, igual que `open()`. Se cierra con `close()`, se puede usar con `read`/`write`,
aparece en `/proc/<pid>/fd` como `socket:[inodo]` y en `lsof`. Cuenta para el límite de archivos abiertos.
Mostrar: `ls -l /proc/$(pgrep servidor)/fd`.

**¿Por qué `accept()` puede bloquear al hilo principal?**
Porque si no hay conexiones completadas en la cola de `listen`, no tiene nada que devolver: el kernel duerme al
hilo (estado S, `wchan inet_csk_accept`) hasta que llegue un cliente (o una señal). Es por diseño: el socket es
bloqueante. Por eso el hilo principal **no** puede atender clientes él mismo; si lo hiciera, mientras esperara
datos de uno no podría aceptar a otros. Delega cada cliente a un hilo y vuelve a `accept`.

**¿Qué ocurre si `recv()` se ejecuta cuando todavía no han llegado datos?**
El hilo se **bloquea**: duerme en la cola de espera del socket (estado S, `wchan wait_woken`), sin consumir CPU.
Lo despiertan: datos que llegan (devuelve cuántos bytes), un FIN (devuelve 0), un RST o error (devuelve -1 con
`errno`), un timeout de `SO_RCVTIMEO` (-1, `EAGAIN`) o una señal (-1, `EINTR`). Si el socket fuera no bloqueante
(`O_NONBLOCK`) devolvería -1 con `EAGAIN` inmediatamente.

**¿Por qué una llamada a `recv()` puede retornar menos bytes de los solicitados?**
Porque `recv(fd, buf, N)` devuelve **lo que haya disponible en ese momento** en el buffer de recepción del kernel,
hasta N bytes, sin esperar a completar N. TCP es un flujo: los datos llegan en segmentos de tamaño variable
(MSS, Nagle, retransmisiones, momento en que se llama). N es un máximo, no una cantidad garantizada. Por eso el
protocolo usa `\n` como delimitador y `recibir_linea` acumula hasta tener una línea. (Demostración: `DEPURAR=1`.)
Lo mismo con `send`: puede enviar menos → `enviar_todo` repite.

### 12.2 Preguntas de la sección 6.3 (hilos)

**¿Por qué se utiliza un hilo independiente por cliente?**
Porque las operaciones de red bloquean. Con un hilo por cliente, cada uno puede bloquearse en su `recv` sin
detener a los demás ni al `accept`; el kernel los planifica por separado y las búsquedas corren en paralelo en
varios núcleos. Los hilos son más ligeros que procesos (`fork`) y comparten memoria (contadores, configuración) sin
necesidad de IPC.

**¿Qué recursos comparten los hilos del servidor y cuáles son propios de cada hilo?**
Comparten: memoria global y heap (contadores, mutex, `ruta_csv`, bandera), **la tabla de descriptores** (todos los
sockets), el código, los manejadores de señales, el PID y `stdout`. Propios: la **pila** (variables locales:
`LectorLineas`, `linea`, `motivo`), los registros y el contador de programa, `errno`, la máscara de señales y el
TID. Por diseño, cada hilo usa solo su `InfoCliente` y su propio `FILE*` del CSV. (Tabla en 4.1.)

**¿Qué ocurre si un cliente permanece conectado pero no envía solicitudes?**
Su hilo se queda dormido en `recv` indefinidamente; no gasta CPU, pero ocupa un hilo, un descriptor y buffers del
kernel. No afecta a los demás. Si se arranca el servidor con el tercer argumento (p. ej. 60), tras 60 s se le
envía `ADIOS` y se cierra. *Keepalive* no lo cerraría porque su equipo sigue respondiendo. (Sección 8.5.)

**¿Cómo detecta el servidor que un cliente cerró normalmente la conexión?**
Dos niveles: (1) a nivel de **aplicación**, el cliente envía `SALIR` y el servidor lo reconoce; (2) a nivel de
**TCP**, cuando el cliente hace `close()` su kernel envía FIN y el `recv()` del servidor **devuelve 0** (fin de
archivo). El código trata `0` como "desconexión remota".

**¿Qué diferencia existe entre cerrar el socket de un cliente y cerrar el socket de escucha?**
`close` del socket de un cliente termina solo esa conexión (FIN a ese cliente) y libera su descriptor; el servidor
sigue aceptando y atendiendo a los demás. `close` del socket de escucha impide nuevas conexiones (llegarían
`Connection refused`), pero las ya aceptadas siguen vivas porque son descriptores independientes. (Tabla en 9.3.)

**¿Qué problemas de concurrencia podrían aparecer si varios hilos modificaran información compartida?**
Condiciones de carrera (actualizaciones perdidas, como el ejemplo de `clientes_activos++` en 8.4), lecturas de datos
a medio modificar, y si se usan varios mutex mal ordenados, interbloqueos. Por eso los contadores compartidos se
modifican solo con `mutex_estadisticas` tomado. El CSV no tiene ese problema porque solo se lee y cada hilo tiene
su propio `FILE*`.

### 12.3 Guion de demostraciones (lo que el PDF dice que pueden pedir)

Prepara: **PC servidor** con 3 terminales (servidor, observación, observación); **PC cliente** con 2 terminales.

**1. Ejecutar cliente y servidor en dos computadores y demostrar la conexión TCP**
```bash
# servidor
make && ./servidor
# cliente
./cliente <IP_servidor> 5000
# en ambos equipos, para mostrar la conexión:
ss -tnp | grep 5000
```
Señala: en el servidor, `LISTEN` en `0.0.0.0:5000` y `ESTAB` con la IP del otro PC; en el cliente, el puerto
efímero. Las direcciones coinciden en espejo. El cliente también imprime `Conexión TCP establecida: IPlocal:puerto
-> IPservidor:5000`.

**2. Mostrar los hilos creados al conectar varios clientes**
```bash
ps -L -o pid,lwp,nlwp,stat,wchan:22,cmd -p $(pgrep servidor)
pstree -p -t $(pgrep servidor)
```
Conecta un cliente más y repite: `NLWP` sube en 1. Desconéctalo: baja en 1. Los TID coinciden con `[TID …]` del
registro del servidor.

**3. Mostrar cuándo y por qué `accept()` o `recv()` quedan bloqueados**
- Mismo `ps -L`: el principal en `inet_csk_accept` (esperando clientes); los de atención en `wait_woken`
  (esperando que su cliente escriba). Todos en `S` y 0 % CPU.
- Con `strace -p <PID>` (o `strace -f ./servidor`): la línea `accept(3, ` queda **sin resultado** hasta que un
  cliente se conecta; `recvfrom(4, ` igual hasta que el cliente consulta.
- Explicación: sockets bloqueantes, el kernel duerme al hilo en una cola de espera hasta que haya conexión/datos.

**4. Desconectar abruptamente un cliente y demostrar que el servidor sigue**
```bash
# en el PC cliente, en otra terminal:
kill -9 $(pgrep cliente)        # o Ctrl+C en el cliente, o cerrar la ventana
```
El servidor imprime `desconexión remota (recv() devolvió 0)`, `NLWP` baja y otro cliente sigue consultando y uno
nuevo puede conectarse. Para una desconexión "de red", desconecta el Wi-Fi/cable del cliente: tras ~45 s el servidor
registra `Connection timed out` (keepalive).

**5. Explicar cómo se detecta y maneja la desconexión**
Ver 9.1: `SALIR` / `recv()==0` / `recv()==-1` con `errno`. En todos los casos: salir del ciclo → `close(fd)` →
contador → `free` → fin del hilo. El hilo principal y los demás hilos no se enteran.

**6. Modificar un parámetro o una condición del protocolo** → sección 12.4.

### 12.4 Modificaciones probables y cómo hacerlas

Después de cualquier cambio: `make` (si tocaste `common.h`, recompila ambos; `make` lo hace solo porque ambos
dependen de él). Si cambias el protocolo, **cliente y servidor deben actualizarse**.

**a) Cambiar el puerto por defecto** — `common.h`:
```c
#define PUERTO_POR_DEFECTO 6000
```
(o sin recompilar: `./servidor 6000` y `./cliente IP 6000`).

**b) Cambiar cuántos resultados se envían** — `common.h`: `#define MAX_RESULTADOS 10`.

**c) Cambiar la orden de terminación** (p. ej. `EXIT` en vez de `SALIR`) — `common.h`:
`#define CMD_SALIR "EXIT"`. Ambos programas usan la constante, así que con recompilar basta.

**d) Cambiar el tamaño de la cola de `listen`** — `common.h`: `#define BACKLOG 5`.

**e) Cambiar el separador de campos** (`|` → `;`) — `common.h`: `#define SEPARADOR_CAMPOS ';'` y en
`procesar_busqueda` (servidor.c) cambiar el formato `"%s|%s|%s|%s|%s|%s|%s"` por `"%s;%s;%s;%s;%s;%s;%s"`.

**f) Que la búsqueda por género sea exacta** (no "contiene") — `servidor.c`, en `fila_coincide`:
```c
case CRITERIO_GENERO:
    return strcasecmp(campos[CAMPO_GENERO], termino) == 0;   /* igual, sin mayúsculas */
```
(`strcasecmp` está en `<strings.h>`; añadir `#include <strings.h>`.)

**g) Agregar un criterio nuevo, por ejemplo por AÑO de lanzamiento** (cambio completo, en 5 pasos):
1. `common.h`: `#define CRIT_ANIO "ANIO"`
2. `servidor.c`, en el `enum Criterio`: añadir `CRITERIO_ANIO,` antes de `CRITERIO_INVALIDO`.
3. `servidor.c`, en `criterio_desde_texto`: `if (strcmp(texto, CRIT_ANIO) == 0) return CRITERIO_ANIO;`
   y en `nombre_criterio`: `case CRITERIO_ANIO: return "año";`
4. `servidor.c`, en `fila_coincide` (la fecha es `AAAA-MM-DD`, así que se comparan los 4 primeros caracteres):
   ```c
   case CRITERIO_ANIO:
       return strncmp(campos[CAMPO_FECHA], termino, 4) == 0 && strlen(termino) == 4;
   ```
5. `cliente.c`: en `mostrar_menu` añadir `printf("  5. Buscar canciones por año\n");` y en el `main`:
   ```c
   } else if (strcmp(opcion, "5") == 0) {
       criterio = CRIT_ANIO;
       pregunta = "Año (AAAA): ";
   ```
Prueba: `BUSCAR ANIO 2020` con `nc`.

**h) Agregar un comando que no sea búsqueda**, p. ej. `ESTADO` que devuelva cuántos clientes hay. En
`atender_cliente`, antes de "comando desconocido":
```c
if (strcmp(linea, "ESTADO") == 0) {
    pthread_mutex_lock(&mutex_estadisticas);
    int activos = clientes_activos;
    long consultas = consultas_totales;
    pthread_mutex_unlock(&mutex_estadisticas);
    if (enviar_linea(info->fd, "INFO %d clientes activos, %ld consultas", activos, consultas) < 0) {
        snprintf(motivo, sizeof(motivo), "desconexión inesperada (send: %s)", strerror(errno));
        break;
    }
    continue;
}
```
(Y en el cliente, una opción de menú que envíe `ESTADO` y lea una línea; o probarlo con `nc`.)

**i) Limitar el número de clientes simultáneos** (p. ej. 3). En `main` del servidor, justo después del `accept`
exitoso:
```c
pthread_mutex_lock(&mutex_estadisticas);
int lleno = (clientes_activos >= 3);
pthread_mutex_unlock(&mutex_estadisticas);
if (lleno) {
    enviar_linea(fd_cliente, RESP_ADIOS " Servidor lleno, intente mas tarde");
    close(fd_cliente);
    continue;
}
```
(El cliente ya trata un `ADIOS` como "el servidor cerró": como lo recibe en lugar del `BIENVENIDO`, dirá que no
recibió el saludo esperado; se podría mejorar mostrando la línea recibida.)

**j) Cambiar el tiempo de inactividad o el keepalive**: argumento 3 del servidor, o las variables `inactivo`,
`intervalo`, `sondas` en `configurar_socket_cliente`.

**k) Usar `pthread_join` en lugar de `pthread_detach`**: no conviene en este diseño porque el principal tendría que
esperar a los hilos y no podría hacer `accept`. Se podría guardar los `pthread_t` en un arreglo y hacer `join` de
todos al apagar el servidor (habría que despertar a los hilos dormidos en `recv`, por ejemplo con
`shutdown(fd, SHUT_RDWR)` sobre sus sockets). Basta con saber explicarlo.

**l) Mensaje de bienvenida distinto**: el texto está en `atender_cliente` (`RESP_BIENVENIDO " %d ..."`).

**m) Usar IPv6**: en el servidor `AF_INET6`, `struct sockaddr_in6`, `in6addr_any`, `INET6_ADDRSTRLEN`; en el cliente
`pistas.ai_family = AF_UNSPEC` (acepta ambos). No es necesario para la práctica (pide IPv4 **o** IPv6).

### 12.5 Preguntas extra que podrían hacerte

- **¿Qué es `SO_REUSEADDR` y por qué está?** Permite hacer `bind` a un puerto que tiene conexiones viejas en
  `TIME_WAIT`. Sin él, al reiniciar el servidor justo después de cerrarlo, `bind` fallaría con `Address already in
  use` durante ~60 s.
- **¿Qué es el backlog de `listen`?** El tamaño de la cola de conexiones ya establecidas (saludo completo) que
  esperan ser retiradas con `accept`. Si se llena, el kernel deja de completar nuevos saludos hasta que haya espacio.
- **¿Qué es `INADDR_ANY` / `0.0.0.0`?** Escuchar en todas las interfaces (Wi-Fi, cable, loopback). Si se hiciera
  `bind` a `127.0.0.1`, solo se podría conectar desde la misma máquina.
- **¿Para qué `htons`?** Para poner el puerto en orden de bytes de red (big-endian). Sin él, en un PC x86 el puerto
  5000 (0x1388) se enviaría como 0x8813 = 34835.
- **¿Qué es `EINTR`?** Una señal interrumpió una llamada bloqueante. No es un fallo real: se reintenta (o, en el
  `accept`, se aprovecha para revisar si hay que apagar el servidor).
- **¿Qué pasa con SIGPIPE?** Ver 4.6 y 9.2.
- **¿Por qué el servidor no muere si `pthread_create` falla?** Se comprueba el código devuelto; se cierra el socket
  de ese cliente, se libera su memoria y se sigue aceptando.
- **¿Por qué `pthread_*` no usa `errno`?** Por diseño del estándar POSIX: devuelven el código de error directamente,
  lo que además es más seguro con hilos.
- **¿Es `errno` compartido entre hilos?** No: cada hilo tiene su propio `errno` (es *thread-local*).
- **¿Qué hace el kernel cuando un proceso muere con sockets abiertos?** Cierra todos sus descriptores: envía FIN (o
  RST si había datos sin leer) a los otros extremos.
- **¿Por qué el servidor responde con `BIENVENIDO`?** Para que el cliente confirme que ya hay un hilo atendiéndolo
  (y para ver en la demostración que el servidor también puede iniciar la comunicación).
- **¿Qué es `TIME_WAIT` y quién lo tiene?** El lado que cierra primero; se observó en `ss` (Observación 2 del README).
- **¿Qué diferencia hay con la práctica 1?** FIFO y memoria compartida solo funcionan dentro de una máquina (usan
  el sistema de archivos o la memoria de ese kernel); los sockets TCP funcionan entre máquinas. En la práctica 1 el
  servidor era iterativo (un cliente a la vez); aquí es concurrente con hilos. En la práctica 1 la sincronización se
  hacía con semáforos entre procesos; aquí, con un mutex entre hilos.
- **¿Cuántos clientes soporta?** Limitado por hilos (memoria virtual de las pilas, `ulimit -u`) y descriptores
  (`ulimit -n`, típicamente 1024). Para miles se usaría un pool de hilos o `epoll`.
- **¿Qué es la caché de páginas?** Ver sección 10.
- **¿El hilo principal hace búsquedas?** No: solo acepta y crea hilos.
- **¿Por qué `setvbuf(stdout, NULL, _IOLBF, 0)`?** Para que cada línea del registro se escriba de inmediato aunque la
  salida se redirija a un archivo (por defecto sería un buffer grande).

### 12.6 Chuleta de una página

```
SERVIDOR:  socket → setsockopt(SO_REUSEADDR) → bind(0.0.0.0:5000) → listen(16)
           loop: accept (bloquea) → malloc(InfoCliente) → pthread_create → pthread_detach
HILO:      BIENVENIDO → loop: recibir_linea (recv bloquea) → BUSCAR/SALIR/ERR
           fin: close(fd) → mutex clientes_activos-- → free(info) → return NULL
CLIENTE:   getaddrinfo → socket → connect → BIENVENIDO → menú → BUSCAR → REG*/FIN|NADA|ERR → SALIR → ADIOS → close
PROTOCOLO: texto, una línea = un mensaje, delimitador '\n', máx 1024 bytes
FLUJO TCP: enviar_todo (repite send) + recibir_linea (buffer acumula hasta '\n')
DESCONEXIÓN: SALIR (normal) | recv=0 (FIN, remota) | recv=-1 ECONNRESET/ETIMEDOUT/EAGAIN (inesperada/inactividad)
SEGURIDAD:  SIGPIPE ignorada + MSG_NOSIGNAL; errores de un cliente solo terminan su hilo
COMPARTIDO: contadores + mutex. NO compartido: pila de cada hilo, FILE* del CSV por consulta
MEMORIA:    getline línea a línea: RSS ≈ 2 MB con CSV de 70 MB
OBSERVAR:   ps -L (NLWP, WCHAN inet_csk_accept / wait_woken), /proc/PID/fd, ss -tanp, lsof -i, strace -f, top -H
```

---

## 13. Problemas frecuentes

| Síntoma | Causa probable | Solución |
|---------|----------------|----------|
| `bind: Address already in use` | Otro servidor sigue corriendo en ese puerto | `pkill servidor` o usar otro puerto; `ss -tlnp \| grep 5000` para ver quién lo usa |
| `connect: Connection refused` | El servidor no está corriendo, o puerto equivocado | Arrancar el servidor; revisar puerto |
| `connect: Connection timed out` / `No route to host` | Firewall o equipos en redes distintas | `sudo ufw allow 5000/tcp`; `ping`; misma red |
| El cliente en otro PC no conecta a la IP `172.x` | Servidor dentro de WSL2 (red NAT) | Usar Linux nativo/VM *bridge* o WSL con red *mirrored* |
| `No se encuentra el dataset` | Se ejecuta el servidor desde otra carpeta | Ejecutar desde `PRACTICA2` o pasar la ruta completa del CSV |
| `make: *** missing separator` | El Makefile tiene espacios en vez de tabuladores | Las órdenes deben empezar con TAB |
| `make: Nothing to be done` | Ya está compilado | Normal; `make clean && make` para forzar |
| `strace: command not found` | No instalado | `sudo apt install strace` |
| `strace -p` da `Operation not permitted` | Protección ptrace | `sudo strace -p PID` |
| Caracteres raros (tildes) en la consola | Terminal no UTF-8 | Usar una terminal UTF-8 (en Linux es lo normal) |
| Ver resultados de "pop" incluye K-Pop | La búsqueda por género es "contiene" | Es el comportamiento definido; ver 12.4 f para hacerla exacta |

---

## 14. Glosario

- **accept**: retira una conexión de la cola de `listen` y devuelve un socket conectado nuevo.
- **backlog**: tamaño de la cola de conexiones pendientes de `listen`.
- **bloqueante**: llamada que duerme al hilo hasta que pueda completarse.
- **buffer**: zona de memoria donde se acumulan datos temporalmente.
- **condición de carrera**: resultado incorrecto que depende del orden en que se intercalan los hilos.
- **descriptor de archivo (fd)**: entero que identifica un recurso abierto (archivo, socket, tubería) en un proceso.
- **detach**: marcar un hilo para que libere sus recursos solo al terminar.
- **EOF**: fin de archivo; en un socket, `recv` devuelve 0 cuando el otro extremo cerró.
- **errno**: variable (por hilo) con el código del último error de una llamada al sistema.
- **FIN / RST**: banderas TCP de cierre ordenado / cierre abrupto.
- **heap / pila**: memoria dinámica (malloc/free) / memoria automática de las variables locales (una pila por hilo).
- **hilo (thread)**: flujo de ejecución dentro de un proceso; comparte memoria con los demás hilos del proceso.
- **join**: esperar a que un hilo termine y recoger su resultado.
- **keepalive**: sondas TCP que detectan si el otro extremo sigue existiendo.
- **LWP / TID**: identificador de un hilo en Linux.
- **mutex**: candado para que solo un hilo a la vez ejecute una sección crítica.
- **protocolo**: reglas acordadas sobre el formato y orden de los mensajes.
- **puerto efímero**: puerto temporal que el kernel asigna al cliente en `connect`.
- **sección crítica**: fragmento de código que accede a datos compartidos y debe ejecutarse en exclusión mutua.
- **señal**: notificación asíncrona del kernel a un proceso (SIGINT, SIGPIPE…).
- **socket**: extremo de una comunicación de red, representado por un descriptor de archivo.
- **syscall (llamada al sistema)**: petición de un programa al kernel.
- **TCP**: protocolo de transporte confiable y orientado a conexión que entrega un flujo de bytes ordenado.
- **TIME_WAIT**: estado temporal de una conexión ya cerrada en el lado que cerró primero.
- **wchan**: función del kernel en la que un proceso/hilo está dormido.
