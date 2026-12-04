/**
 * Filtres biquad (formules RBJ "Audio EQ Cookbook").
 *
 * Utilisés par le moteur audio pour :
 *   - le passe-bande [300-3000 Hz] de l'inversion (passe-haut + passe-bas en cascade),
 *   - les deux "shelf" (bas/haut) de la tonalité.
 *
 * biquad_process est en static inline : il est appelé ~10 fois par échantillon à 44,1 kHz,
 * on évite donc l'appel de fonction.
 */
#ifndef BIQUAD_H
#define BIQUAD_H

#include <stdbool.h>

typedef struct {
    float b0, b1, b2, a1, a2;
    float x1, x2, y1, y2;
} biquad_t;

// Passe-bas / passe-haut 2e ordre. Remet aussi l'état du filtre à zéro.
void biquad_init_lowpass(biquad_t *bq, float fc_hz, float q, float fs_hz);
void biquad_init_highpass(biquad_t *bq, float fc_hz, float q, float fs_hz);

// Shelf RBJ (pente S=1), mêmes formules que l'encodeur. type_bas=true -> "bas", false -> "haut".
// Ne change que les coefficients (l'état est gardé) : on peut l'appeler pendant que le son joue
// sans faire de clic.
void biquad_set_shelf(biquad_t *bq, bool type_bas, float fc_hz, float gain_db, float fs_hz);

static inline float biquad_process(biquad_t *bq, float x)
{
    float y = bq->b0 * x + bq->b1 * bq->x1 + bq->b2 * bq->x2 - bq->a1 * bq->y1 - bq->a2 * bq->y2;
    bq->x2 = bq->x1;
    bq->x1 = x;
    bq->y2 = bq->y1;
    bq->y1 = y;
    return y;
}

#endif // BIQUAD_H
