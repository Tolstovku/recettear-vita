#pragma once
#include "party.h"

/* Retail 437028 sets the outer count to one. At 455d16 the ten inner
 * model records are eligible only when the signed model ID is nonnegative. */
static inline int vita_party_model_slot(const party_t *party)
{
    for (int i=0;i<PARTY_RECS;i++)
        if (party->recs[i][0]>=0) return i;
    return -1;
}
