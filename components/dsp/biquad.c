#include "biquad.h"
#include <math.h>

static void biquad_store(biquad_t *bq, float b0, float b1, float b2, float a0, float a1, float a2)
{
    bq->b0 = b0 / a0;
    bq->b1 = b1 / a0;
    bq->b2 = b2 / a0;
    bq->a1 = a1 / a0;
    bq->a2 = a2 / a0;
}

void biquad_init_lowpass(biquad_t *bq, float fc_hz, float q, float fs_hz)
{
    float w0 = 2.0f * (float)M_PI * fc_hz / fs_hz;
    float alpha = sinf(w0) / (2.0f * q);
    float cosw0 = cosf(w0);

    biquad_store(bq,
                 (1.0f - cosw0) / 2.0f, 1.0f - cosw0, (1.0f - cosw0) / 2.0f,
                 1.0f + alpha, -2.0f * cosw0, 1.0f - alpha);
    bq->x1 = bq->x2 = bq->y1 = bq->y2 = 0.0f;
}

void biquad_init_highpass(biquad_t *bq, float fc_hz, float q, float fs_hz)
{
    float w0 = 2.0f * (float)M_PI * fc_hz / fs_hz;
    float alpha = sinf(w0) / (2.0f * q);
    float cosw0 = cosf(w0);

    biquad_store(bq,
                 (1.0f + cosw0) / 2.0f, -(1.0f + cosw0), (1.0f + cosw0) / 2.0f,
                 1.0f + alpha, -2.0f * cosw0, 1.0f - alpha);
    bq->x1 = bq->x2 = bq->y1 = bq->y2 = 0.0f;
}

void biquad_set_shelf(biquad_t *bq, bool type_bas, float fc_hz, float gain_db, float fs_hz)
{
    float A = powf(10.0f, gain_db / 40.0f);
    float w0 = 2.0f * (float)M_PI * fc_hz / fs_hz;
    float c = cosf(w0);
    float s = sinf(w0);
    float alpha = (s / 2.0f) * sqrtf(2.0f); // pente S = 1
    float k = 2.0f * sqrtf(A) * alpha;

    if (type_bas) {
        biquad_store(bq,
                     A * ((A + 1.0f) - (A - 1.0f) * c + k),
                     2.0f * A * ((A - 1.0f) - (A + 1.0f) * c),
                     A * ((A + 1.0f) - (A - 1.0f) * c - k),
                     (A + 1.0f) + (A - 1.0f) * c + k,
                     -2.0f * ((A - 1.0f) + (A + 1.0f) * c),
                     (A + 1.0f) + (A - 1.0f) * c - k);
    } else {
        biquad_store(bq,
                     A * ((A + 1.0f) + (A - 1.0f) * c + k),
                     -2.0f * A * ((A - 1.0f) + (A + 1.0f) * c),
                     A * ((A + 1.0f) + (A - 1.0f) * c - k),
                     (A + 1.0f) - (A - 1.0f) * c + k,
                     2.0f * ((A - 1.0f) - (A + 1.0f) * c),
                     (A + 1.0f) - (A - 1.0f) * c - k);
    }
    // Les états (x1,x2,y1,y2) ne sont pas remis à zéro : seuls les coefficients changent quand le
    // joystick bouge, pour éviter un clic audible à chaque mise à jour.
}
