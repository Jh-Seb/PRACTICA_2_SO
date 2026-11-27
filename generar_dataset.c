/*
 * ============================================================================
 *  generar_dataset.c
 *  Práctica 2 - Sistemas Operativos (UNAL)
 * ============================================================================
 *
 *  Genera un archivo CSV grande con el MISMO formato que track_metadata.csv:
 *
 *      track_id,track_title,artist_name,genre,release_date,is_explicit,duration_ms
 *
 *  El enunciado pide que la solución funcione con archivos lo bastante grandes
 *  para que se note la diferencia entre "datos en disco" y "datos residentes
 *  en memoria". Con, por ejemplo, 1 000 000 de filas (~70 MB) se puede
 *  comparar el tamaño del archivo (ls -lh) con la memoria del servidor
 *  (VmRSS en /proc/<pid>/status, o la columna RES de top), que se mantiene
 *  pequeña porque el servidor lee una línea a la vez.
 *
 *  Uso:
 *      ./generar_dataset <archivo_salida> <num_registros> [semilla]
 *
 *  Ejemplo:
 *      ./generar_dataset dataset_grande.csv 1000000
 *
 *  Con la misma semilla siempre se genera el mismo archivo (reproducible).
 *  Los IDs son track_0000001, track_0000002, ... (7 dígitos).
 * ============================================================================
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Géneros del dataset original. */
static const char *GENEROS[] = {
    "Pop", "Hip-Hop", "Rock", "Dance/Electronic", "R&B",
    "Indie/Alternative", "Latin", "K-Pop"
};

/* Palabras para construir títulos variados. */
static const char *PALABRAS[] = {
    "Midnight", "Fire", "Dreams", "Ocean", "Neon", "Heart", "City", "Golden",
    "Echo", "Summer", "Shadow", "Wild", "Electric", "Rain", "Gravity", "Velvet"
};

/* Número de elementos de un arreglo estático. */
#define CANTIDAD(arreglo) (sizeof(arreglo) / sizeof((arreglo)[0]))

/* Número de artistas distintos ("Artist 1" ... "Artist 500"). */
#define NUM_ARTISTAS 500

/* Entero pseudoaleatorio en el rango [minimo, maximo]. */
static long aleatorio(long minimo, long maximo)
{
    return minimo + (long)(rand() % (int)(maximo - minimo + 1));
}

int main(int argc, char *argv[])
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "Uso: %s <archivo_salida> <num_registros> [semilla]\n",
                argv[0]);
        return EXIT_FAILURE;
    }

    /* Validar el número de registros. */
    char *fin = NULL;
    errno = 0;
    long registros = strtol(argv[2], &fin, 10);
    if (errno != 0 || *fin != '\0' || registros <= 0 || registros > 9999999) {
        fprintf(stderr, "Número de registros inválido (1 - 9999999): %s\n",
                argv[2]);
        return EXIT_FAILURE;
    }

    unsigned int semilla = 2026;
    if (argc == 4) {
        semilla = (unsigned int)strtoul(argv[3], NULL, 10);
    }
    srand(semilla);

    FILE *salida = fopen(argv[1], "w");
    if (salida == NULL) {
        fprintf(stderr, "No se pudo crear '%s': %s\n", argv[1], strerror(errno));
        return EXIT_FAILURE;
    }

    /* Cabecera. */
    if (fprintf(salida, "track_id,track_title,artist_name,genre,"
                        "release_date,is_explicit,duration_ms\n") < 0) {
        perror("fprintf");
        fclose(salida);
        return EXIT_FAILURE;
    }

    for (long i = 1; i <= registros; i++) {
        const char *palabra1 = PALABRAS[aleatorio(0, CANTIDAD(PALABRAS) - 1)];
        const char *palabra2 = PALABRAS[aleatorio(0, CANTIDAD(PALABRAS) - 1)];
        const char *genero   = GENEROS[aleatorio(0, CANTIDAD(GENEROS) - 1)];

        int escrito = fprintf(salida,
                              "track_%07ld,%s %s %ld,Artist %ld,%s,"
                              "%04ld-%02ld-%02ld,%ld,%ld\n",
                              i,
                              palabra1, palabra2, i,          /* título      */
                              aleatorio(1, NUM_ARTISTAS),     /* artista     */
                              genero,                         /* género      */
                              aleatorio(1990, 2026),          /* año         */
                              aleatorio(1, 12),               /* mes         */
                              aleatorio(1, 28),               /* día         */
                              aleatorio(0, 1),                /* explícita   */
                              aleatorio(90000, 420000));      /* duración ms */
        if (escrito < 0) {
            perror("fprintf");
            fclose(salida);
            return EXIT_FAILURE;
        }
    }

    /* fclose vacía el buffer de stdio; si falla, el archivo puede estar
     * incompleto (por ejemplo, disco lleno). */
    if (fclose(salida) != 0) {
        perror("fclose");
        return EXIT_FAILURE;
    }

    printf("Generado '%s' con %ld registros (semilla %u).\n",
           argv[1], registros, semilla);
    return EXIT_SUCCESS;
}
