/**
 * Oscillateur numérique (porteuse de l'inversion).
 *
 * Une table de cosinus de 1024 points, lue par un accumulateur de phase 32 bits : les 10 bits du
 * haut de la phase donnent l'index dans la table.
 */
#ifndef CARRIER_H
#define CARRIER_H

#include <stdint.h>

#define CARRIER_TABLE_SIZE  1024
#define CARRIER_TABLE_SHIFT 22 // 32 - log2(1024)

typedef struct {
    uint32_t phase;
} carrier_t;

extern float carrier_table[CARRIER_TABLE_SIZE];

// Remplit la table de cosinus. À appeler une fois avant carrier_next.
void carrier_table_init(void);

// Avance la phase d'un échantillon à la fréquence freq_hz et retourne cos(phase).
static inline float carrier_next(carrier_t *c, float freq_hz, float fs_hz)
{
    uint32_t step = (uint32_t)((freq_hz / fs_hz) * 4294967296.0f);
    c->phase += step;
    return carrier_table[(c->phase >> CARRIER_TABLE_SHIFT) & (CARRIER_TABLE_SIZE - 1)];
}

#endif // CARRIER_H
