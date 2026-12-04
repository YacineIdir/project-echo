#include "carrier.h"
#include <math.h>

float carrier_table[CARRIER_TABLE_SIZE];

void carrier_table_init(void)
{
    for (int i = 0; i < CARRIER_TABLE_SIZE; i++) {
        carrier_table[i] = cosf(2.0f * (float)M_PI * (float)i / (float)CARRIER_TABLE_SIZE);
    }
}
